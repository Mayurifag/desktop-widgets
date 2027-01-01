#include "desktop.h"
#include "fields.h"
#include <curl/curl.h>
#include <stdlib.h>

typedef struct {
    char *label, *entity;
} Device;

static char *path, *origin, *authorization, *query;
static GPtrArray *devices;
static int sending, failed;

static void init(void) {
    path = settings_path("home-assistant.ejson");
    if (!g_file_test(path, G_FILE_TEST_EXISTS)) g_clear_pointer(&path, g_free);
    else if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) g_error("Cannot initialize curl");
}

static gboolean prepare(gint64 now) {
    (void)now;
    return path != NULL;
}

static void free_device(gpointer data) {
    Device *device = data;
    g_free(device->label);
    g_free(device->entity);
    g_free(device);
}

static gboolean configure_devices(void) {
    g_autofree char *data = command(NULL, (const char *[]){"ejson", "decrypt", path, NULL});
    if (!data) return FALSE;
    json_object *config = json_tokener_parse(data);
    const char *url = string(json_object_object_get(config, "url"));
    const char *token = string(json_object_object_get(config, "token"));
    json_object *repellents = json_object_object_get(config, "repellents");
    g_autoptr(GPtrArray) list = g_ptr_array_new_with_free_func(free_device);
    g_autoptr(GString) body = g_string_new("{\"template\":\"{{ [");
    if (!url || !token || !g_regex_match_simple("\\Ahttps://[a-zA-Z0-9.-]+(:[0-9]+)?/?\\z", url, 0, 0) ||
        !g_regex_match_simple("\\A[a-zA-Z0-9._-]+\\z", token, 0, 0) ||
        (repellents && !json_object_is_type(repellents, json_type_array)))
        goto done;
    size_t count = repellents ? json_object_array_length(repellents) : 0;
    if (count >= G_MAXINT) goto done;
    for (size_t i = 0; i <= count; i++) {
        json_object *entry = i ? item(repellents, i - 1) : config;
        const char *id = string(json_object_object_get(entry, "entity_id"));
        const char *name = string(json_object_object_get(entry, "name"));
        const char *timer = string(json_object_object_get(entry, "timer"));
        if (!id || !g_regex_match_simple("\\A(switch|light)\\.[a-z0-9_]+\\z", id, 0, 0)) goto done;
        if (i && (!name || !*name || !timer || !g_regex_match_simple("\\Atime\\.[a-z0-9_]+\\z", timer, 0, 0)))
            goto done;
        Device *device = g_new(Device, 1);
        device->label = i ? g_strdup_printf("%s repellent", name) : g_strdup("Lamp");
        device->entity = g_strdup(id);
        g_ptr_array_add(list, device);
        g_string_append_printf(body, "%s[states('%s')", i ? "," : "", id);
        if (i) g_string_append_printf(body, ",states('%s')", timer);
        g_string_append_c(body, ']');
    }
    g_string_append(body, "] | to_json }}\"}");
    query = g_string_free(g_steal_pointer(&body), FALSE);
    devices = g_steal_pointer(&list);
    origin = g_strdup(url);
    if (g_str_has_suffix(origin, "/")) origin[strlen(origin) - 1] = '\0';
    authorization = g_strdup_printf("Authorization: Bearer %s", token);
done:
    json_object_put(config);
    return authorization != NULL;
}

static size_t append(char *bytes, size_t size, size_t count, void *data) {
    GString *text = data;
    if (size != 1 || count > 65536 - text->len) return 0;
    g_string_append_len(text, bytes, (gssize)count);
    return count;
}

static long call(int action, GString *response) {
    g_autofree char *url = NULL, *body = NULL;
    if (action) {
        Device *device = devices->pdata[abs(action) - 1];
        const char *entity = device->entity;
        const char *domain = g_str_has_prefix(entity, "switch.") ? "switch" : "light";
        url = g_strdup_printf("%s/api/services/%s/turn_%s", origin, domain, action > 0 ? "on" : "off");
        body = g_strdup_printf("{\"entity_id\":\"%s\"}", entity);
    } else url = g_strdup_printf("%s/api/template", origin);
    CURL *curl = curl_easy_init();
    if (!curl) return 0;
    long status = 0;
    struct curl_slist *headers = curl_slist_append(NULL, authorization);
    struct curl_slist *json = headers ? curl_slist_append(headers, "Content-Type: application/json") : NULL;
    if (json) {
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, json);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, response);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body ? body : query);
        if (curl_easy_perform(curl) == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    }
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    return status;
}

static char *remaining(const char *timer) {
    if (!timer || !g_regex_match_simple("\\A[0-9]{2}:[0-5][0-9]:[0-5][0-9]\\z", timer, 0, 0)) return NULL;
    int hours = atoi(timer), minutes = atoi(timer + 3);
    if (hours) return g_strdup_printf("%dh %02dm", hours, minutes);
    if (minutes) return g_strdup_printf("%dm", minutes);
    return g_strdup("<1m");
}

static void collect(Request *request) {
    if (!authorization && !configure_devices()) {
        row(request->rows, "Home · Check EJSON", NULL);
        return;
    }
    g_autoptr(GString) response = g_string_new(NULL);
    long status = call(request->action, response);
    if (request->action) {
        request->result = status == 200;
        return;
    }
    json_object *data = status == 200 ? json_tokener_parse(response->str) : NULL;
    if (!json_object_is_type(data, json_type_array) || json_object_array_length(data) != devices->len) {
        row(request->rows, status == 401 || status == 403 ? "Home · Access denied" : "Home · Unavailable", NULL);
    } else {
        for (guint i = 0; i < devices->len; i++) {
            Device *device = devices->pdata[i];
            json_object *values = item(data, i);
            const char *state = string(item(values, 0));
            gboolean on = !g_strcmp0(state, "on");
            const char *value = on ? "On" : !g_strcmp0(state, "off") ? "Off" : "Unavailable";
            Row *r = row(request->rows, device->label, value);
            if (i && on) r->suffix = remaining(string(item(values, 1)));
        }
    }
    json_object_put(data);
}

static gboolean finish(Request *request) {
    if (request->action) {
        failed = request->result ? 0 : abs(request->action);
        return FALSE;
    }
    gboolean changed = sending != 0;
    if (!request->widget->action) sending = 0;
    return changed;
}

static void cancel_action(void) { sending = 0; }

static void send_power(int action);

static void draw(Canvas *c, GPtrArray *rows) {
    for (guint i = 0; i < rows->len; i++) {
        Row *r = rows->pdata[i];
        int id = (int)i + 1;
        if (!r->value) heading(c, r->label, NULL);
        else if (!strcmp(r->value, "Unavailable")) draw_pair(c, r);
        else if (abs(sending) == id) {
            draw_pair(c, &(Row){.label = r->label, .value = sending > 0 ? "Turning on…" : "Turning off…"});
        } else {
            gboolean on = !strcmp(r->value, "On");
            toggle(c, r, on, sending ? NULL : send_power, on ? -id : id);
            if (failed == id) draw_pair(c, &(Row){.label = "Command failed. Try again.", .value = ""});
        }
    }
}

Widget lamp_widget = {.id = "lamp",
                      .ac = 30,
                      .battery = 60,
                      .init = init,
                      .cancel_action = cancel_action,
                      .prepare = prepare,
                      .collect = collect,
                      .finish = finish,
                      .render = draw};

static void send_power(int action) {
    GPtrArray *rows = lamp_widget.rows;
    guint index = (guint)abs(action) - 1;
    if (sending || !rows || index >= rows->len) return;
    Row *r = rows->pdata[index];
    if (g_strcmp0(r->value, action > 0 ? "Off" : "On")) return;
    sending = action;
    failed = 0;
    refresh_widget(&lamp_widget, action);
}
