#include "desktop.h"
#include "fields.h"
#ifdef __APPLE__
#include "platforms/macos/preview.h"
#endif

static char *script, *python;
static double position;

static void init(void) {
    g_autofree char *dir = g_build_filename(g_get_home_dir(), ".local/share/desktop-widgets/twitch", NULL);
    script = g_build_filename(dir, "twitch.py", NULL);
#ifdef _WIN32
    python = g_build_filename(dir, "Scripts", "python.exe", NULL);
#else
    python = g_build_filename(dir, "bin", "python", NULL);
#endif
}

static gboolean prepare(gint64 now) {
    (void)now;
    return g_file_test(script, G_FILE_TEST_IS_REGULAR);
}

static gboolean add_stream(GPtrArray *rows, json_object *stream) {
    const char *login = string(json_object_object_get(stream, "login"));
    const char *name = string(json_object_object_get(stream, "name"));
    const char *display = string(json_object_object_get(stream, "display"));
    const char *avatar = string(json_object_object_get(stream, "avatar"));
    json_object *viewers = json_object_object_get(stream, "viewers");
    if (!login || !*login || strspn(login, G_CSET_A_2_Z G_CSET_a_2_z G_CSET_DIGITS "_") != strlen(login) ||
        !json_object_is_type(viewers, json_type_int) || json_object_get_int64(viewers) < 0)
        return FALSE;
    Row *r = row(rows, name && *name ? name : login, display ? display : json_object_get_string(viewers));
    r->url = g_strconcat("https://www.twitch.tv/", login, NULL);
    if (avatar) {
        gsize size;
        r->avatar = g_base64_decode(avatar, &size);
        if (size != AVATAR_BYTES) g_clear_pointer(&r->avatar, g_free);
    }
    return TRUE;
}

static void collect(Request *request) {
    GPtrArray *rows = request->rows;
    g_autofree char *output = command(NULL, (const char *[]){python, "-I", script, NULL});
    json_object *result = output ? json_tokener_parse(output) : NULL;
    json_object *streams = json_object_object_get(result, "streams");
    const char *status = "Twitch · Unavailable";
    if (json_object_get_boolean(json_object_object_get(result, "offline"))) status = "Twitch · Helium offline";
    else if (json_object_get_boolean(json_object_object_get(result, "signedOut"))) status = "Twitch · Sign in";
    else if (json_object_is_type(streams, json_type_array) && json_object_array_length(streams) <= G_MAXINT / 21) {
        status = "Twitch · No one live";
        for (size_t i = 0; i < json_object_array_length(streams); i++) {
            if (!add_stream(rows, item(streams, i))) {
                g_ptr_array_set_size(rows, 0);
                status = "Twitch · Unavailable";
                break;
            }
        }
    }
    if (!rows->len) row(rows, status, NULL);
    json_object_put(result);
}

static void open_stream(int index);

static void draw(Canvas *c, GPtrArray *rows) {
    Row *first = rows->pdata[0];
    if (!first->value) {
        heading(c, first->label, NULL);
        return;
    }
    char title[48];
    g_snprintf(title, sizeof title, "Twitch · %u live", rows->len);
    heading(c, title, NULL);
    scroll_list(c, rows, TWITCH_ROWS, &position, open_stream);
}

Widget twitch_widget = {.id = "twitch",
                        .ac = 300,
                        .battery = 300,
#ifdef __APPLE__
                        .power = TRUE,
#endif
                        .init = init,
                        .prepare = prepare,
                        .collect = collect,
                        .render = draw};

static void open_stream(int index) {
    GPtrArray *rows = twitch_widget.rows;
    if ((guint)index >= rows->len) return;
    Row *stream = rows->pdata[index];
    if (!stream->url) return;
#ifdef __APPLE__
    open_twitch(stream->url);
#else
    g_autoptr(GError) error = NULL;
    g_app_info_launch_default_for_uri(stream->url, NULL, &error);
    if (error) g_warning("Cannot open Twitch: %s", error->message);
#endif
}
