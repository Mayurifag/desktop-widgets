#include "desktop.h"
#include <gdk/gdkwayland.h>
#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <wayland-client.h>
#include <mntent.h>
#include <sys/statvfs.h>
#include <unistd.h>

static GtkWidget *window;
static guint timer, timeout_id;
static struct wl_callback *frame;
static gboolean showing;

gboolean monitoring_repositories(void) { return FALSE; }

static char *read_value(const char *base, const char *name) {
    g_autofree char *path = g_build_filename(base, name, NULL);
    char *value = NULL;
    return g_file_get_contents(path, &value, NULL, NULL) ? g_strstrip(value) : NULL;
}

static gint64 number(const char *base, const char *name) {
    g_autofree char *text = read_value(base, name);
    gint64 value;
    return text && g_ascii_string_to_signed(text, 10, 0, G_MAXINT64, &value, NULL) ? value : -1;
}

static int minutes(const char *path) {
    gint64 seconds = number(path, "time_to_empty_now");
    if (seconds > 0) return (int)MIN(seconds / 60, G_MAXINT);
    gint64 left = number(path, "energy_now"), rate = number(path, "power_now");
    if (left < 0 || rate <= 0) {
        left = number(path, "charge_now");
        rate = number(path, "current_now");
    }
    if (left < 0 || left > G_MAXINT64 / 60 || rate <= 0) return -1;
    return (int)MIN(left * 60 / rate, G_MAXINT);
}

static Power supplies(const char *root, GPtrArray *accessories) {
    Power p = {.percent = -1, .minutes = -1};
    g_autoptr(GDir) dir = g_dir_open(root, 0, NULL);
    if (!dir) return p;
    p.known = p.ac = TRUE;
    const char *entry;
    int count = 0, sum = 0;
    while ((entry = g_dir_read_name(dir))) {
        g_autofree char *path = g_build_filename(root, entry, NULL);
        g_autofree char *type = read_value(path, "type");
        if (g_strcmp0(type, "Battery")) continue;
        g_autofree char *scope = read_value(path, "scope");
        gboolean device = !g_strcmp0(scope, "Device");
        if (device != (accessories != NULL) || number(path, "present") == 0) continue;
        gint64 level = number(path, "capacity");
        if (device) {
            if (level < 0 || level >= 100) continue;
            if (!count++) row(accessories, "Bluetooth batteries", NULL);
            g_autofree char *label = read_value(path, "model_name");
            g_autofree char *value = g_strdup_printf("%d%%", (int)level);
            row(accessories, label ? label : entry, value);
            continue;
        }
        g_autofree char *status = read_value(path, "status");
        if (level < 0 || level > 100 || !status || !strcmp(status, "Unknown"))
            return (Power){.percent = -1, .minutes = -1};
        sum += (int)level;
        count++;
        if (!strcmp(status, "Discharging")) {
            p.ac = FALSE;
            p.minutes = minutes(path);
        }
    }
    if (count && !accessories) p.percent = sum / count;
    if (count > 1) p.minutes = -1;
    return p;
}

Power power_status(void) { return supplies("/sys/class/power_supply", NULL); }

gboolean snapshot(Snapshot *s) {
    g_autofree char *stat = read_value("/proc", "stat");
    guint64 ticks[8];
    if (!stat || sscanf(stat, "cpu %lu %lu %lu %lu %lu %lu %lu %lu", &ticks[0], &ticks[1], &ticks[2], &ticks[3],
                        &ticks[4], &ticks[5], &ticks[6], &ticks[7]) != 8)
        return FALSE;
    for (int i = 0; i < 8; i++)
        s->total += ticks[i];
    s->idle = ticks[3] + ticks[4];
    long hz = sysconf(_SC_CLK_TCK), page_size = sysconf(_SC_PAGESIZE);
    if (hz <= 0 || page_size <= 0) return FALSE;
    s->seconds_per_tick = 1.0 / (double)hz;
    guint64 page = (guint64)page_size;
    g_autoptr(GDir) proc = g_dir_open("/proc", 0, NULL);
    if (!proc) return FALSE;
    const char *entry;
    while ((entry = g_dir_read_name(proc))) {
        if (!g_ascii_isdigit(entry[0])) continue;
        char path[64];
        g_snprintf(path, sizeof path, "/proc/%s", entry);
        g_autofree char *text = read_value(path, "stat");
        char *left = text ? strchr(text, '(') : NULL, *right = text ? strrchr(text, ')') : NULL;
        if (!left || !right || right <= left || right[1] != ' ') continue;
        *right = 0;
        g_auto(GStrv) fields = g_strsplit(right + 2, " ", 23);
        if (g_strv_length(fields) < 22) continue;
        Process p = {.pid = (guint)atoi(entry),
                     .name = g_strdup(left + 1),
                     .birth = g_ascii_strtoull(fields[19], NULL, 10),
                     .ticks = g_ascii_strtoull(fields[11], NULL, 10) + g_ascii_strtoull(fields[12], NULL, 10),
                     .memory = page * g_ascii_strtoull(fields[21], NULL, 10)};
        g_array_append_val(s->list, p);
    }
    FILE *mem = fopen("/proc/meminfo", "r");
    if (!mem) return TRUE;
    char line[256], key[64];
    guint64 kb, available = 0;
    while (fgets(line, sizeof line, mem)) {
        if (sscanf(line, "%63s %lu", key, &kb) != 2) continue;
        if (!strcmp(key, "MemTotal:")) s->ram = kb * 1024;
        if (!strcmp(key, "MemAvailable:")) available = kb * 1024;
    }
    fclose(mem);
    if (s->ram >= available) s->used = s->ram - available;
    return TRUE;
}

static gboolean mountpoint(const char *path) {
    FILE *file = setmntent("/proc/self/mounts", "r");
    if (!file) return FALSE;
    struct mntent mount;
    char buffer[8192];
    gboolean found = FALSE;
    while (getmntent_r(file, &mount, buffer, sizeof buffer)) {
        if (!strcmp(path, mount.mnt_dir)) {
            found = TRUE;
            break;
        }
    }
    endmntent(file);
    return found;
}

void sensors(Request *request) {
    GPtrArray *rows = request->rows;
    row(rows, "System", NULL);
    g_autoptr(GDir) devices = g_dir_open("/sys/class/hwmon", 0, NULL);
    g_autoptr(GArray) fans = g_array_new(FALSE, FALSE, sizeof(unsigned));
    const char *entry;
    double heat = 0;
    int readings = 0;
    while (devices && (entry = g_dir_read_name(devices))) {
        g_autofree char *path = g_build_filename("/sys/class/hwmon", entry, NULL);
        g_autofree char *name = read_value(path, "name");
        gboolean cpu = !g_strcmp0(name, "coretemp") || !g_strcmp0(name, "k10temp") || !g_strcmp0(name, "cpu_thermal") ||
                       !g_strcmp0(name, "zenpower");
        g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
        const char *field;
        while (dir && (field = g_dir_read_name(dir))) {
            if (!g_str_has_suffix(field, "_input")) continue;
            if (cpu && g_str_has_prefix(field, "temp")) {
                gint64 t = number(path, field);
                if (t >= 0) {
                    heat += (double)t / 1000.;
                    readings++;
                }
            } else if (g_str_has_prefix(field, "fan")) {
                gint64 speed = number(path, field);
                if (speed < 0 || speed > 100000) continue;
                unsigned rpm = (unsigned)speed;
                g_array_append_val(fans, rpm);
            }
        }
    }
    if (readings || fans->len) thermal_row(rows, readings ? heat / readings : -1, fans);
    supplies("/sys/class/power_supply", rows);
    struct statvfs fs = {0};
    statvfs(g_get_home_dir(), &fs);
    guint64 available = fs.f_bavail * fs.f_frsize;
    row(rows, fs.f_blocks && available < 26843545600ULL ? "Low disk space" : "Disk space", NULL);
    disk(rows, "Home", available, fs.f_blocks * fs.f_frsize);
    const char *sd = g_getenv("SD_MOUNT");
    if (sd && *sd) {
        if (!mountpoint(sd) || statvfs(sd, &fs)) disk(rows, "SD card", 0, 0);
        else disk(rows, "SD card", fs.f_bavail * fs.f_frsize, fs.f_blocks * fs.f_frsize);
    }
}

gboolean proxy_running(gboolean *known) {
    g_autofree char *state = command(
        NULL, (const char *[]){"systemctl", "show", "-p", "ActiveState", "--value", "proxies-cfg-singbox", NULL});
    if (!state) return FALSE;
    g_strstrip(state);
    *known = !strcmp(state, "active") || !strcmp(state, "inactive") || !strcmp(state, "failed");
    return !strcmp(state, "active");
}

static gboolean deliver(gpointer data) {
    complete(data);
    return G_SOURCE_REMOVE;
}

void post_result(Request *request) { g_idle_add(deliver, request); }

void redraw(void) {
    if (showing) gtk_widget_queue_draw(window);
}

static gboolean pause_refresh(gpointer data) {
    (void)data;
    timeout_id = 0;
    showing = FALSE;
    visibility(FALSE);
    return G_SOURCE_REMOVE;
}

static void ready(void *data, struct wl_callback *callback, uint32_t time) {
    (void)data;
    (void)time;
    wl_callback_destroy(callback);
    frame = NULL;
    g_clear_handle_id(&timeout_id, g_source_remove);
    if (showing) tick();
    else {
        showing = TRUE;
        visibility(TRUE);
    }
}

static gboolean next_frame(gpointer data) {
    (void)data;
    static const struct wl_callback_listener listener = {.done = ready};
    timer = 0;
    if (frame) return G_SOURCE_REMOVE;
    struct wl_surface *surface = gdk_wayland_window_get_wl_surface(gtk_widget_get_window(window));
    frame = wl_surface_frame(surface);
    wl_callback_add_listener(frame, &listener, NULL);
    wl_surface_commit(surface);
    if (showing) timeout_id = g_timeout_add(250, pause_refresh, NULL);
    return G_SOURCE_REMOVE;
}

void arm_timer(int milliseconds) {
    g_clear_handle_id(&timer, g_source_remove);
    if (milliseconds > 0 && !frame) timer = g_timeout_add((guint)milliseconds, next_frame, NULL);
}

static void mapped(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    timer = g_idle_add(next_frame, NULL);
}

static void unmapped(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    g_clear_handle_id(&timer, g_source_remove);
    g_clear_handle_id(&timeout_id, g_source_remove);
    g_clear_pointer(&frame, wl_callback_destroy);
    showing = FALSE;
    visibility(FALSE);
}

static gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
    (void)data;
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    if (showing) render(cr, gtk_widget_get_allocated_height(widget));
    return TRUE;
}

static gboolean input(GtkWidget *widget, GdkEvent *event, gpointer data) {
    (void)widget;
    (void)data;
    switch (event->type) {
    case GDK_LEAVE_NOTIFY:
        pointer(-1, -1, FALSE);
        break;
    case GDK_MOTION_NOTIFY:
        pointer(event->motion.x, event->motion.y, FALSE);
        break;
    case GDK_BUTTON_PRESS:
        if (event->button.button == 1) pointer(event->button.x, event->button.y, TRUE);
        break;
    case GDK_SCROLL:
        if (event->scroll.direction == GDK_SCROLL_SMOOTH) scroll_by(event->scroll.delta_y * 32);
        else scroll_by(event->scroll.direction == GDK_SCROLL_UP ? -48 : 48);
        break;
    default:
        return FALSE;
    }
    return TRUE;
}

static void place(GdkDisplay *display, GdkMonitor *changed, gpointer data) {
    (void)changed;
    (void)data;
    GdkMonitor *monitor = NULL;
    if (placement.monitor && placement.monitor <= gdk_display_get_n_monitors(display))
        monitor = gdk_display_get_monitor(display, placement.monitor - 1);
    GtkWindow *layer = GTK_WINDOW(window);
    gtk_layer_set_monitor(layer, monitor);
    Placement p = placement;
    if (!monitor) monitor = gdk_display_get_primary_monitor(display);
    if (monitor) {
        GdkRectangle area;
        gdk_monitor_get_workarea(monitor, &area);
        p = fit_placement(area.width, area.height);
    }
    GtkLayerShellEdge edge = p.right ? GTK_LAYER_SHELL_EDGE_RIGHT : GTK_LAYER_SHELL_EDGE_LEFT;
    gtk_layer_set_anchor(layer, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(layer, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(layer, edge, TRUE);
    gtk_layer_set_margin(layer, GTK_LAYER_SHELL_EDGE_TOP, p.top);
    gtk_layer_set_margin(layer, edge, p.inset);
    gtk_layer_set_margin(layer, GTK_LAYER_SHELL_EDGE_BOTTOM, p.bottom_margin);
}

int main(int argc, char **argv) {
    gdk_set_allowed_backends("wayland");
    if (!gtk_init_check(&argc, &argv) || !gtk_layer_is_supported()) return 1;
    desktop_init();
    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_app_paintable(window, TRUE);
    gtk_widget_set_visual(window, gdk_screen_get_rgba_visual(gtk_widget_get_screen(window)));
    gtk_layer_init_for_window(GTK_WINDOW(window));
    gtk_layer_set_namespace(GTK_WINDOW(window), "desktop-widgets");
    gtk_layer_set_layer(GTK_WINDOW(window), GTK_LAYER_SHELL_LAYER_BOTTOM);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(window), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    GdkDisplay *display = gtk_widget_get_display(window);
    place(display, NULL, NULL);
    g_signal_connect(display, "monitor-added", G_CALLBACK(place), NULL);
    g_signal_connect(display, "monitor-removed", G_CALLBACK(place), NULL);
    gtk_widget_set_size_request(window, WIDTH, -1);
    gtk_widget_add_events(window, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_BUTTON_PRESS_MASK |
                                      GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(window, "map", G_CALLBACK(mapped), NULL);
    g_signal_connect(window, "unmap", G_CALLBACK(unmapped), NULL);
    g_signal_connect(window, "draw", G_CALLBACK(draw), NULL);
    g_signal_connect(window, "event", G_CALLBACK(input), NULL);
    gtk_widget_show_all(window);
    gtk_main();
    return 0;
}
