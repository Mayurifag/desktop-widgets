#include "desktop.h"

void format_size(char out[64], guint64 bytes) {
    if (bytes >= 1000000000) g_snprintf(out, 64, "%.1f GB", (double)bytes / 1e9);
    else if (bytes >= 1000000) g_snprintf(out, 64, "%.0f MB", (double)bytes / 1e6);
    else if (bytes >= 1000) g_snprintf(out, 64, "%.0f kB", (double)bytes / 1e3);
    else g_snprintf(out, 64, "%" G_GUINT64_FORMAT " B", bytes);
}

void disk(GPtrArray *rows, const char *name, guint64 available, guint64 total) {
    if (!total) {
        row(rows, name, "Not mounted");
        return;
    }
    char value[64];
    g_snprintf(value, sizeof value, "%.1f GB · %.0f%% free", (double)available / 1e9,
               100.0 * (double)available / (double)total);
    row(rows, name, value);
}

void thermal_row(GPtrArray *rows, double temperature, const GArray *fans) {
    char value[32] = "Unavailable";
    if (temperature >= 0) g_snprintf(value, sizeof value, "%.0f °C", temperature);
    Row *cpu = row(rows, "CPU", value);
    if (!fans->len) return;
    unsigned first = g_array_index(fans, unsigned, 0), low = first, high = first;
    for (guint i = 1; i < fans->len; i++) {
        unsigned rpm = g_array_index(fans, unsigned, i);
        low = MIN(low, rpm);
        high = MAX(high, rpm);
    }
    cpu->highlighted = temperature >= 0 && high > 0;
    if (!high) cpu->suffix = g_strdup(" · Fans off");
    else if (low == high) cpu->suffix = g_strdup_printf(" · %u RPM", high);
    else if (fans->len == 2) cpu->suffix = g_strdup_printf(" · %u/%u RPM", first, g_array_index(fans, unsigned, 1));
    else cpu->suffix = g_strdup_printf(" · %u–%u RPM", low, high);
}

static void draw(Canvas *c, GPtrArray *rows) {
    heading(c, ((Row *)rows->pdata[0])->label, NULL);
    char value[64] = "Unavailable";
    if (power.known && power.percent >= 0) {
        char eta[40];
        if (power.ac) g_strlcpy(eta, "AC power", sizeof eta);
        else if (power.minutes < 0) g_strlcpy(eta, "estimating…", sizeof eta);
        else if (power.minutes < 60) g_snprintf(eta, sizeof eta, "ETA %d min", power.minutes);
        else g_snprintf(eta, sizeof eta, "ETA %dh %dm", power.minutes / 60, power.minutes % 60);
        g_snprintf(value, sizeof value, "%d%% (%s)", power.percent, eta);
    }
#ifdef __APPLE__
    char *label = "Mac battery";
#else
    char *label = "Battery";
#endif
    if (!power.known || power.percent >= 0) draw_pair(c, &(Row){.label = label, .value = value});
    draw_rows(c, rows, 1);
}

Widget system_widget = {.id = "system", .ac = 60, .battery = 60, .power = TRUE, .collect = sensors, .render = draw};
