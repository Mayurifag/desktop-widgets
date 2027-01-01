#include "desktop.h"

const char *code_dir, *chezmoi_dir;
Power power;
gboolean needs_power;

static GThreadPool *workers;
static int generation;
static gboolean visible;
static gint64 power_due, minute;

static void free_row(gpointer data) {
    Row *r = data;
    g_free(r->label);
    g_free(r->value);
    g_free(r->detail);
    g_free(r->removed);
    g_free(r->suffix);
    g_free(r->zone);
    g_free(r->url);
    g_free(r->avatar);
    g_free(r);
}

Row *row(GPtrArray *rows, const char *label, const char *value) {
    Row *r = g_new0(Row, 1);
    r->label = g_utf8_make_valid(label, -1);
    r->value = g_strdup(value);
    g_ptr_array_add(rows, r);
    return r;
}

gboolean current(const Request *request) {
    return request->action || request->generation == g_atomic_int_get(&generation);
}

static void collect(gpointer data, gpointer context) {
    (void)context;
    Request *request = data;
    int action = g_atomic_int_get(&request->queued_action);
    if (current(request) && (!action || g_atomic_int_exchange(&request->queued_action, 0))) {
        request->action = action;
        request->widget->collect(request);
    }
    post_result(request);
}

void desktop_init(void) {
    configure();
    code_dir = g_getenv("CODE_DIR");
    chezmoi_dir = g_getenv("CHEZMOI_DIR");
    if (!code_dir) code_dir = g_build_filename(g_get_home_dir(), "Code", NULL);
    if (!chezmoi_dir) chezmoi_dir = g_build_filename(g_get_home_dir(), ".local/share/chezmoi", NULL);
    for (guint i = 0; i < widget_count; i++) {
        Widget *w = widgets[i];
        needs_power |= w->power || w->ac != w->battery;
        if (w->init) w->init();
        if (w->load) {
            w->rows = g_ptr_array_new_with_free_func(free_row);
            w->load(w->rows);
        }
    }
}

static int interval(const Widget *w) { return power.ac ? w->ac : w->battery; }

static void start(Widget *w) {
    if (!workers) {
        workers = g_thread_pool_new(collect, NULL, 2, TRUE, NULL);
        if (!workers) g_error("Cannot start collection workers");
    }
    Request *request = g_new0(Request, 1);
    request->widget = w;
    request->generation = g_atomic_int_get(&generation);
    request->rows = g_ptr_array_new_with_free_func(free_row);
    request->queued_action = w->action;
    w->action = 0;
    w->refresh = FALSE;
    w->pending = request;
    if (!g_thread_pool_push(workers, request, NULL)) g_error("Cannot queue refresh");
}

static void update_power(gint64 now) {
    Power p = power_status();
    if (p.ac != power.ac) {
        for (guint i = 0; i < widget_count; i++) {
            Widget *w = widgets[i];
            if (w->due > now) w->due = w->due - interval(w) + (p.ac ? w->ac : w->battery);
        }
    }
    if (p.ac != power.ac || p.known != power.known || p.percent != power.percent || p.minutes != power.minutes)
        redraw();
    power = p;
#ifdef __APPLE__
    power_due = now + 60;
#else
    power_due = now + (p.ac ? 5 : 15);
#endif
}

void tick(void) {
    if (!visible) return;
    gint64 now = g_get_monotonic_time() / G_USEC_PER_SEC;
    if (needs_power && now >= power_due) update_power(now);
    gint64 next = needs_power ? power_due : G_MAXINT64;
    gint64 wall = g_get_real_time();
    gint64 current_minute = wall / G_TIME_SPAN_MINUTE;
    gboolean clock = FALSE;
    for (guint i = 0; i < widget_count; i++) {
        Widget *w = widgets[i];
        if (w->load) continue;
        if (w->on_minute) {
            clock = TRUE;
            if (!w->rows || minute != current_minute) {
                if (!w->rows) w->rows = g_ptr_array_new_with_free_func(free_row);
                else g_ptr_array_set_size(w->rows, 0);
                w->on_minute(w->rows, wall / G_USEC_PER_SEC);
            }
            continue;
        }
        clock |= w->clock && w->rows && w->rows->len;
        if (w->pending) continue;
        if (w->due <= now) {
            if (!w->prepare || w->prepare(now)) {
                start(w);
                continue;
            }
            w->due = now + interval(w);
        }
        next = MIN(next, w->due);
    }
    gint64 delay = next == G_MAXINT64 ? G_MAXINT64 : next * G_USEC_PER_SEC - g_get_monotonic_time();
    if (clock) {
        if (minute != current_minute) redraw();
        minute = current_minute;
        delay = MIN(delay, G_TIME_SPAN_MINUTE - wall % G_TIME_SPAN_MINUTE);
    }
    arm_timer(delay == G_MAXINT64 ? 0 : (int)MAX((delay + 999) / 1000, 1));
}

void visibility(gboolean show) {
    if (show == visible) return;
    visible = show;
    if (!show) {
        g_atomic_int_inc(&generation);
        arm_timer(0);
        for (guint i = 0; i < widget_count; i++) {
            Widget *w = widgets[i];
            if ((w->pending && g_atomic_int_exchange(&w->pending->queued_action, 0)) || w->action) {
                w->action = 0;
                if (w->cancel_action) w->cancel_action();
            }
            if (w->hide) w->hide();
        }
        return;
    }
    power_due = 0;
    tick();
    redraw();
}

void power_changed(void) {
    if (!needs_power) return;
    power_due = 0;
    tick();
}

void refresh_widget(Widget *w, int action) {
    if (action && !visible) {
        if (w->cancel_action) w->cancel_action();
        return;
    }
    w->refresh = TRUE;
    w->action = action;
    w->due = 0;
    tick();
    if (visible) redraw();
}

static gboolean equal_rows(GPtrArray *a, GPtrArray *b) {
    if (!a || a->len != b->len) return FALSE;
    for (guint i = 0; i < a->len; i++) {
        Row *x = a->pdata[i], *y = b->pdata[i];
        if (g_strcmp0(x->label, y->label) || g_strcmp0(x->value, y->value) || g_strcmp0(x->detail, y->detail) ||
            g_strcmp0(x->removed, y->removed) || g_strcmp0(x->suffix, y->suffix) || g_strcmp0(x->zone, y->zone) ||
            g_strcmp0(x->url, y->url) || x->highlighted != y->highlighted || !x->avatar != !y->avatar ||
            (x->avatar && memcmp(x->avatar, y->avatar, AVATAR_BYTES)))
            return FALSE;
    }
    return TRUE;
}

void complete(Request *request) {
    Widget *w = request->widget;
    w->pending = NULL;
    if (current(request)) {
        gboolean changed = w->finish && w->finish(request);
        if (!request->action && !equal_rows(w->rows, request->rows)) {
            g_clear_pointer(&w->rows, g_ptr_array_unref);
            w->rows = g_steal_pointer(&request->rows);
            changed = TRUE;
        }
        if (changed && visible) redraw();
        w->due = w->refresh || request->action ? 0 : g_get_monotonic_time() / G_USEC_PER_SEC + interval(w);
    }
    g_clear_pointer(&request->rows, g_ptr_array_unref);
    g_free(request);
    tick();
}
