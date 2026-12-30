#include "desktop.h"
#include "fields.h"

static void terminal(GPtrArray *rows) {
    g_autoptr(GError) error = NULL;
    json_object *sections = read_settings_object("terminal.json", &error);
    if (g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) return;
    if (!sections) goto invalid;
    json_object_object_foreach(sections, title, shortcuts) {
        if (!*title || !json_object_is_type(shortcuts, json_type_object)) goto invalid;
        if (!json_object_object_length(shortcuts)) continue;
        row(rows, title, NULL);
        json_object_object_foreach(shortcuts, action, keys) {
            const char *binding = string(keys);
            if (!*action || !binding || !*binding || strlen(binding) != (size_t)json_object_get_string_len(keys))
                goto invalid;
            row(rows, action, binding);
        }
    }
    json_object_put(sections);
    return;
invalid:
    json_object_put(sections);
    g_ptr_array_set_size(rows, 0);
    row(rows, "Terminal", "Check terminal.json");
}

Widget terminal_widget = {.id = "terminal", .load = terminal};
