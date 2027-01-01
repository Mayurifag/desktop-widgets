#include "desktop.h"

static void format_memory(char out[64], guint64 bytes) {
    if (bytes >= BYTES_PER_GB) g_snprintf(out, 64, "%.1f GB", (double)bytes / BYTES_PER_GB);
    else if (bytes >= BYTES_PER_MB) g_snprintf(out, 64, "%.0f MB", (double)bytes / BYTES_PER_MB);
    else if (bytes >= BYTES_PER_KB) g_snprintf(out, 64, "%.0f kB", (double)bytes / BYTES_PER_KB);
    else g_snprintf(out, 64, "%" G_GUINT64_FORMAT " B", bytes);
}

typedef struct {
    const char *name;
    double cpu;
    guint64 memory;
    guint count;
} Group;

static const char *group_name(const char *name) {
    if (!g_ascii_strncasecmp(name, "python", 6)) return "Python";
    if (!g_ascii_strcasecmp(name, "opencode") || !g_ascii_strcasecmp(name, "opencode-pty") ||
        !g_ascii_strcasecmp(name, "opencode.exe"))
        return "OpenCode";
    if (!strcmp(name, "steam_osx") || !strcmp(name, "steamwebhelper") || !strcmp(name, "Steam Helper")) return "Steam";
    if (g_str_has_prefix(name, "iTermServer")) return "iTerm";
    if (g_str_has_prefix(name, "Karabiner-") || g_str_has_prefix(name, "org.pqrs.Karabiner-"))
        return "Karabiner-Elements";
    return name;
}

static void rank(GPtrArray *rows, GHashTable *groups, gboolean ram) {
    Group *top[5] = {0};
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, groups);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        Group *group = value;
        double amount = ram ? (double)group->memory : group->cpu;
        if (amount <= 0) continue;
        for (size_t i = 0; i < G_N_ELEMENTS(top); i++) {
            if (top[i]) {
                double other = ram ? (double)top[i]->memory : top[i]->cpu;
                if (other > amount || (other == amount && strcmp(top[i]->name, group->name) < 0)) continue;
            }
            memmove(top + i + 1, top + i, (G_N_ELEMENTS(top) - i - 1) * sizeof *top);
            top[i] = group;
            break;
        }
    }
    if (!top[0]) row(rows, "None reported", "");
    for (size_t i = 0; i < G_N_ELEMENTS(top) && top[i]; i++) {
        Group *g = top[i];
        char text[64];
        if (ram) format_memory(text, g->memory);
        else g_snprintf(text, sizeof text, "%.1f%%", g->cpu);
        row(rows, g->name, text)->detail =
            g_strdup_printf("%s (%u %s)", g->name, g->count, g->count == 1 ? "process" : "processes");
    }
}

static void free_process(gpointer data) { g_free(((Process *)data)->name); }

static gboolean take(Snapshot *sample) {
    sample->list = g_array_new(FALSE, FALSE, sizeof(Process));
    g_array_set_clear_func(sample->list, free_process);
    if (snapshot(sample)) return TRUE;
    g_array_unref(sample->list);
    return FALSE;
}

static void processes(Request *request) {
    static Snapshot previous;
    static gint64 last;
    Snapshot sample = {0};
    if (!previous.list || g_get_monotonic_time() - last > 90 * G_USEC_PER_SEC) {
        g_clear_pointer(&previous.list, g_array_unref);
        previous = (Snapshot){0};
        if (!take(&previous)) {
            previous.list = NULL;
            row(request->rows, "System stats unavailable", NULL);
            return;
        }
        last = g_get_monotonic_time();
        g_usleep(200000);
    }
    if (!current(request)) return;
    if (!take(&sample)) {
        row(request->rows, "System stats unavailable", NULL);
        return;
    }
    gint64 now = g_get_monotonic_time();
    double scale = 100.0 * G_USEC_PER_SEC * sample.seconds_per_tick / (double)MAX(1, now - last);
    g_autoptr(GHashTable) old = g_hash_table_new(g_direct_hash, g_direct_equal);
    g_autoptr(GHashTable) groups = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
    for (guint i = 0; i < previous.list->len; i++) {
        Process *p = &g_array_index(previous.list, Process, i);
        g_hash_table_insert(old, GUINT_TO_POINTER(p->pid), p);
    }
    for (guint i = 0; i < sample.list->len; i++) {
        Process *p = &g_array_index(sample.list, Process, i);
        const char *name = group_name(p->name);
        Group *group = g_hash_table_lookup(groups, name);
        if (!group) {
            group = g_new0(Group, 1);
            group->name = name;
            g_hash_table_insert(groups, (gpointer)name, group);
        }
        Process *before = g_hash_table_lookup(old, GUINT_TO_POINTER(p->pid));
        if (before && before->birth == p->birth && p->ticks >= before->ticks)
            group->cpu += (double)(p->ticks - before->ticks) * scale;
        group->memory += p->memory;
        group->count++;
    }
    char title[128] = "CPU";
    guint64 elapsed = sample.total - previous.total, idle = sample.idle - previous.idle;
    if (sample.total > previous.total && idle <= elapsed)
        g_snprintf(title, sizeof title, "CPU · %.1f%% used", 100.0 * (double)(elapsed - idle) / (double)elapsed);
    row(request->rows, title, NULL);
    rank(request->rows, groups, FALSE);
    g_snprintf(title, sizeof title, "RAM used · %.1f / %.1f GB", (double)sample.used / BYTES_PER_GB,
               (double)sample.ram / BYTES_PER_GB);
    row(request->rows, sample.ram ? title : "RAM", NULL);
    rank(request->rows, groups, TRUE);
    g_array_unref(previous.list);
    previous = sample;
    last = now;
}

Widget processes_widget = {.id = "processes", .ac = 5, .battery = 60, .collect = processes};
