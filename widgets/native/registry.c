#include "desktop.h"
#include <json-c/json.h>
#include <stdlib.h>

#define WIDGET(name) extern Widget name##_widget;
#include "registry.def"
#undef WIDGET

static Widget *const registry[] = {
#define WIDGET(name) &name##_widget,
#include "registry.def"
#undef WIDGET
};

Widget *widgets[G_N_ELEMENTS(registry)];
guint widget_count;
Placement placement = {.inset = 20, .top = 16, .bottom_margin = 20};

Placement fit_placement(int width, int height) {
    Placement p = placement;
    p.inset = MIN(p.inset, MAX(0, width - WIDTH));
    if (p.top + p.bottom_margin >= height) p.top = p.bottom_margin = 0;
    return p;
}

char *settings_path(const char *name) {
    return g_build_filename(g_get_home_dir(), ".config", "ubersicht-widgets", name, NULL);
}

json_object *read_settings_object(const char *name, GError **error) {
    g_autofree char *path = settings_path(name);
    g_autofree char *text = NULL;
    gsize length;
    if (!g_file_get_contents(path, &text, &length, error)) return NULL;
    if (length >= G_MAXINT || !g_utf8_validate_len(text, length, NULL)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            length >= G_MAXINT ? "File too large." : "Expected UTF-8 text without NUL bytes.");
        return NULL;
    }
    json_tokener *parser = json_tokener_new();
    json_tokener_set_flags(parser, JSON_TOKENER_STRICT);
    json_object *object = json_tokener_parse_ex(parser, text, (int)length + 1);
    enum json_tokener_error status = json_tokener_get_error(parser);
    json_tokener_free(parser);
    if (status == json_tokener_success && json_object_is_type(object, json_type_object)) return object;
    json_object_put(object);
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        status == json_tokener_success ? "Expected a JSON object." : json_tokener_error_desc(status));
    return NULL;
}

static void invalid(const char *message) G_GNUC_NORETURN;
static void invalid(const char *message) {
    g_printerr("desktop.json: %s\n", message);
    exit(EXIT_FAILURE);
}

static Widget *lookup(const char *id) {
    for (guint i = 0; i < G_N_ELEMENTS(registry); i++)
        if (!strcmp(id, registry[i]->id)) return registry[i];
    invalid("Unknown widget. Check the names in registry.def.");
}

static const char *string(json_object *value) {
    if (!json_object_is_type(value, json_type_string) ||
        strlen(json_object_get_string(value)) != (size_t)json_object_get_string_len(value))
        invalid("Expected a string.");
    return json_object_get_string(value);
}

static int number(json_object *value, int min, int max, const char *error) {
    if (!json_object_is_type(value, json_type_int)) invalid(error);
    int64_t n = json_object_get_int64(value);
    if (n < min || n > max) invalid(error);
    return (int)n;
}

static void intervals(json_object *values) {
    if (!json_object_is_type(values, json_type_object)) invalid("Expected an object for intervals.");
    json_object_object_foreach(values, id, times) {
        Widget *widget = lookup(id);
        if (!widget->collect) invalid("Only polling widgets accept intervals.");
        if (!json_object_is_type(times, json_type_object)) invalid("Expected ac or battery intervals.");
        json_object_object_foreach(times, key, value) {
            int seconds = number(value, 1, 86400, "Use whole seconds from 1 to 86400.");
            if (!strcmp(key, "ac")) widget->ac = seconds;
            else if (!strcmp(key, "battery")) widget->battery = seconds;
            else invalid("Interval keys must be ac or battery.");
        }
    }
}

static void layout(json_object *config) {
    json_object_object_foreach(config, key, value) {
        if (!strcmp(key, "widgets")) {
            if (!json_object_is_type(value, json_type_array)) invalid("Expected an array of widget names.");
            widget_count = 0;
            for (size_t i = 0; i < json_object_array_length(value); i++) {
                Widget *widget = lookup(string(json_object_array_get_idx(value, i)));
                for (guint j = 0; j < widget_count; j++)
                    if (widgets[j] == widget) invalid("List each widget only once.");
                widgets[widget_count++] = widget;
            }
        } else if (!strcmp(key, "intervals")) intervals(value);
        else if (!strcmp(key, "corner")) {
            const char *corner = string(value);
            if (strcmp(corner, "top-left") && strcmp(corner, "top-right") && strcmp(corner, "bottom-left") &&
                strcmp(corner, "bottom-right"))
                invalid("Use top-left, top-right, bottom-left or bottom-right.");
            placement.right = g_str_has_suffix(corner, "right");
            placement.bottom = g_str_has_prefix(corner, "bottom");
        } else if (!strcmp(key, "monitor")) {
            placement.monitor = number(value, 1, G_MAXINT, "Monitor numbers start at 1.");
        } else {
            int *margin = !strcmp(key, "inset")    ? &placement.inset
                          : !strcmp(key, "top")    ? &placement.top
                          : !strcmp(key, "bottom") ? &placement.bottom_margin
                                                   : NULL;
            if (!margin) invalid("Unknown setting. Check the keys in BUILD.md.");
            *margin = number(value, 0, 32767, "Use whole margins from 0 to 32767.");
        }
    }
}

void configure(void) {
    widget_count = G_N_ELEMENTS(registry);
    for (guint i = 0; i < widget_count; i++) {
        Widget *w = registry[i];
        gboolean timed = w->collect && w->ac >= 1 && w->ac <= 86400 && w->battery >= 1 && w->battery <= 86400;
        int sources = (w->load != NULL) + (w->on_minute != NULL) + (w->collect != NULL);
        if (!w->id || !*w->id || lookup(w->id) != w || sources != 1 || (w->collect && !timed))
            g_error("Invalid widget registration at position %u", i + 1);
        widgets[i] = w;
    }
    g_autoptr(GError) error = NULL;
    json_object *config = read_settings_object("desktop.json", &error);
    if (config) {
        layout(config);
        json_object_put(config);
    } else if (!g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) invalid(error->message);
    if (!widget_count) exit(EXIT_SUCCESS);
    for (guint i = 0; i < widget_count; i++)
        widgets[i]->enabled = TRUE;
}
