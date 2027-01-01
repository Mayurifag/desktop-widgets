#include "desktop.h"
#include "fields.h"

enum { OFF = 1, NORMAL, TCP, UDP };
static const char *const modes[] = {[OFF] = "Off", [NORMAL] = "Normal", [TCP] = "🇮🇹  TCP", [UDP] = "🇮🇹  UDP"};
static int mode, switching;
static gboolean failed;

static gboolean switch_mode(const char *path, int target) {
    static const char *const targets[] = {
        [OFF] = "teardown", [NORMAL] = "normal", [TCP] = "travel-tcp", [UDP] = "travel-udp"};
#ifdef __APPLE__
    g_autofree char *cli = g_find_program_in_path("kpxc-cli");
    if (!cli) return FALSE;
#endif
    g_autoptr(GSubprocessLauncher) launcher =
        g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_subprocess_launcher_set_cwd(launcher, path);
    g_autoptr(GSubprocess) child =
        g_subprocess_launcher_spawn(launcher, NULL, "mise", "exec", "--", "make", targets[target], NULL);
    return child && g_subprocess_wait_check(child, NULL, NULL);
}

static char *status(const char *root) {
    const char *program = g_getenv("SING_BOX_STATUS");
    if (program && *program) return command(NULL, (const char *[]){program, "--json", NULL});
#ifdef __APPLE__
    g_autofree char *script = g_build_filename(root, "macos/status.sh", NULL);
    return command(NULL, (const char *[]){script, "--json", NULL});
#else
    gboolean known = FALSE;
    gboolean running = proxy_running(&known);
    if (!known) return NULL;
#ifdef _WIN32
    const char *config = "windows/runtime/config.json";
#else
    const char *config = "linux/runtime/config.json";
#endif
    g_autofree char *path = g_build_filename(root, config, NULL);
    gboolean read = running && g_file_test(path, G_FILE_TEST_IS_REGULAR);
    return command(root, (const char *[]){"jq", read ? "-ces" : "-cn", "--arg", "card",
                                          read      ? "config"
                                          : running ? "unknown"
                                                    : "off",
                                          "-f", "shared/config_status.jq", read ? config : NULL, NULL});
#endif
}

static void routing(Request *request) {
    g_autofree char *root = g_build_filename(code_dir, "proxies-cfg", NULL);
    if (request->action) {
        request->result = switch_mode(root, request->action);
        return;
    }
    if (!g_file_test(root, G_FILE_TEST_IS_DIR)) return;
    g_autofree char *text = status(root);
    json_object *card = text ? json_tokener_parse(text) : NULL;
    const char *title = string(json_object_object_get(card, "heading"));
    json_object *rows = json_object_object_get(card, "rows");
    if (!title || !json_object_is_type(rows, json_type_array)) {
        row(request->rows, "sing-box · Unavailable", NULL);
    } else if (!strcmp(title, "sing-box · Unknown")) {
        row(request->rows, "sing-box · Mode unreadable", NULL);
    } else {
        Row *header = row(request->rows, title, NULL);
        if (!strcmp(title, "sing-box · Off")) request->result = OFF;
        for (size_t i = 0; i < json_object_array_length(rows); i++) {
            json_object *fields = item(rows, i);
            const char *label = string(item(fields, 0)), *value = string(item(fields, 1));
            const char *detail = string(item(fields, 2));
            if (!label || !value || request->result == OFF) continue;
            if (!g_strcmp0(detail, "direct")) {
                request->result = NORMAL;
                g_free(header->detail);
                header->detail = g_strdup("Direct by default");
            } else if (!g_strcmp0(detail, "travel-tcp") || !g_strcmp0(detail, "travel-udp")) {
                request->result = !strcmp(detail, "travel-tcp") ? TCP : UDP;
                g_free(header->detail);
                header->detail = g_strdup_printf("Italy · %s", value);
            } else if (g_strcmp0(detail, "proxy_it")) {
                row(request->rows, label, value)->detail = g_strdup(detail);
            }
        }
    }
    json_object_put(card);
}

static gboolean finish(Request *request) {
    if (request->action) {
        switching = 0;
        failed = !request->result;
        return TRUE;
    }
    gboolean changed = mode != request->result;
    mode = request->result;
    return changed;
}

static void cancel_action(void) { switching = 0; }

static void select_mode(int target);

static void draw(Canvas *c, GPtrArray *rows) {
    Row *header = rows->pdata[0];
    if (switching) {
        char title[80];
        g_snprintf(title, sizeof title, "Switching to %s…", modes[switching]);
        heading(c, switching == OFF ? "Turning off sing-box…" : title, NULL);
    } else heading(c, mode ? "sing-box" : header->label, header->detail);
    draw_rows(c, rows, 1);
    if (mode) {
        Click click = switching ? NULL : select_mode;
        advance(c, 3);
        button(c, modes[OFF], 6, 32, mode == OFF, click, OFF);
        button(c, modes[NORMAL], 40, 56, mode == NORMAL, click, NORMAL);
        button(c, modes[TCP], 98, 59, mode == TCP, click, TCP);
        button(c, modes[UDP], 159, 59, mode == UDP, click, UDP);
        advance(c, 21);
    }
    if (failed) draw_pair(c, &(Row){.label = "Switch failed", .value = ""});
}

Widget routing_widget = {.id = "routing",
                         .ac = 15,
                         .battery = 15,
                         .cancel_action = cancel_action,
                         .collect = routing,
                         .finish = finish,
                         .render = draw};

static void select_mode(int target) {
    if (switching || target == mode) return;
    switching = target;
    failed = FALSE;
    refresh_widget(&routing_widget, target);
}
