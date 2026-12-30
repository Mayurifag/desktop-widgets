#include "desktop.h"
#include <curl/curl.h>
#include "fields.h"
#include <math.h>

static void init(void) {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) g_error("Cannot initialize curl");
}

static const char *condition(int code) {
    switch (code) {
    case 0:
        return "Clear";
    case 1:
        return "Fair";
    case 2:
        return "Partly cldy";
    case 3:
        return "Overcast";
    case 45:
    case 48:
        return "Fog";
    case 51:
    case 53:
    case 55:
        return "Drizzle";
    case 56:
    case 57:
        return "Frz. drizzle";
    case 61:
    case 63:
    case 65:
        return "Rain";
    case 66:
    case 67:
        return "Frz. rain";
    case 71:
    case 73:
    case 75:
    case 77:
        return "Snow";
    case 80:
    case 81:
    case 82:
        return "Showers";
    case 85:
    case 86:
        return "Snow shwr";
    case 95:
    case 97:
        return "T-storm";
    case 96:
    case 99:
        return "Hailstorm";
    default:
        return "";
    }
}

static size_t append(char *bytes, size_t size, size_t n, void *data) {
    GString *text = data;
    if (size != 1 || n > 1000000 - text->len) return 0;
    g_string_append_len(text, bytes, (gssize)n);
    return n;
}

static int cancel_hidden(void *data, curl_off_t total, curl_off_t now, curl_off_t up, curl_off_t sent) {
    (void)total;
    (void)now;
    (void)up;
    (void)sent;
    return !current(data);
}

static json_object *forecast(Request *request, const char *lat, const char *lon) {
    g_autofree char *url =
        g_strdup_printf("https://api.open-meteo.com/v1/forecast?"
                        "latitude=%s&longitude=%s&current=temperature_2m,weather_code&forecast_days=1",
                        lat, lon);
    g_autoptr(GString) text = g_string_new(NULL);
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, text);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, cancel_hidden);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, request);
    CURLcode result = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    return result == CURLE_OK ? json_tokener_parse(text->str) : NULL;
}

static gboolean numeric(json_object *obj) {
    return (json_object_is_type(obj, json_type_double) || json_object_is_type(obj, json_type_int)) &&
           __builtin_isfinite(json_object_get_double(obj));
}

static void weather(Request *request) {
    g_autofree char *path = settings_path("cities.json");
    g_autofree char *text = NULL;
    if (!g_file_get_contents(path, &text, NULL, NULL)) return;
    json_object *cities = json_tokener_parse(text);
    g_autoptr(GString) lat = g_string_new(NULL);
    g_autoptr(GString) lon = g_string_new(NULL);
    if (!json_object_is_type(cities, json_type_array)) goto invalid;
    for (size_t i = 0; i < json_object_array_length(cities); i++) {
        json_object *city = item(cities, i);
        json_object *x = json_object_object_get(city, "latitude");
        json_object *y = json_object_object_get(city, "longitude");
        const char *name = string(json_object_object_get(city, "name"));
        const char *zone = string(json_object_object_get(city, "timeZone"));
        if (!numeric(x) || !numeric(y) || fabs(json_object_get_double(x)) > 90 ||
            fabs(json_object_get_double(y)) > 180 || !name || !zone || !*zone || *zone == '/' || strstr(zone, "..") ||
            strchr(zone, '\\'))
            goto invalid;
        json_object *show_time = json_object_object_get(city, "showTime");
        if (show_time && !json_object_is_type(show_time, json_type_boolean)) goto invalid;
        Row *place = row(request->rows, name, "No weather");
        if (!show_time || json_object_get_boolean(show_time)) place->zone = g_strdup(zone);
        char number[G_ASCII_DTOSTR_BUF_SIZE];
        g_string_append_printf(lat, "%s%s", i ? "," : "",
                               g_ascii_dtostr(number, sizeof number, json_object_get_double(x)));
        g_string_append_printf(lon, "%s%s", i ? "," : "",
                               g_ascii_dtostr(number, sizeof number, json_object_get_double(y)));
    }
    json_object_put(cities);
    if (!lat->len || !current(request)) return;
    json_object *data = forecast(request, lat->str, lon->str);
    for (guint i = 0; i < request->rows->len; i++) {
        json_object *place = json_object_is_type(data, json_type_array) ? item(data, i) : (i == 0 ? data : NULL);
        json_object *values = json_object_object_get(place, "current");
        json_object *temp = json_object_object_get(values, "temperature_2m");
        json_object *code = json_object_object_get(values, "weather_code");
        if (!numeric(temp)) continue;
        Row *r = request->rows->pdata[i];
        const char *label = numeric(code) ? condition(json_object_get_int(code)) : "";
        g_free(r->value);
        r->value = g_strdup_printf("%.0f°C%s%s", json_object_get_double(temp), *label ? " · " : "", label);
    }
    json_object_put(data);
    return;
invalid:
    json_object_put(cities);
    g_ptr_array_set_size(request->rows, 0);
    row(request->rows, "Weather", "Cities unavailable");
}

Widget weather_widget = {
    .id = "weather", .ac = 900, .battery = 900, .clock = TRUE, .summary = TRUE, .init = init, .collect = weather};
