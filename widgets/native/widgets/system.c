#include "desktop.h"

void disk(GPtrArray *rows, const char *name, guint64 available, guint64 total) {
    if (!total) {
        row(rows, name, "Not mounted");
        return;
    }
    char value[64];
    g_snprintf(value, sizeof value, "%.1f GB · %.0f%% free", (double)available / BYTES_PER_GB,
               100.0 * (double)available / (double)total);
    row(rows, name, value);
}

void home_disk(GPtrArray *rows, guint64 available, guint64 total) {
    disk(rows, total && available < (25ULL << 30) ? "Low disk space" : "Disk space", available, total);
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
    draw_rows(c, rows, 0);
}

Widget system_widget = {
    .id = "system", .ac = 60, .battery = 60, .power = TRUE, .summary = TRUE, .collect = sensors, .render = draw};
