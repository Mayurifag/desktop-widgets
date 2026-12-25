#pragma once

#include "widget.h"
#include <cairo.h>
#include <gio/gio.h>
#include <stdint.h>

#define WIDTH 224

typedef struct {
    gboolean right, bottom;
    int inset, top, bottom_margin, monitor;
} Placement;

typedef struct {
    gboolean known, ac;
    int percent, minutes;
} Power;

typedef struct {
    guint64 birth, ticks, memory;
    guint pid;
    char *name;
} Process;

typedef struct {
    GArray *list;
    guint64 total, idle, used, ram;
    double seconds_per_tick;
} Snapshot;

extern const char *code_dir, *chezmoi_dir;
extern Placement placement;
extern Power power;
extern gboolean needs_power;
extern Widget *widgets[];
extern guint widget_count;
void configure(void);
Placement fit_placement(int width, int height);
char *settings_path(const char *name);
void disk(GPtrArray *rows, const char *name, guint64 available, guint64 total);
void thermal_row(GPtrArray *rows, double temperature, const GArray *fans);
void sensors(Request *request);
gboolean snapshot(Snapshot *sample);
Power power_status(void);
gboolean proxy_running(gboolean *known);
void desktop_init(void);
void visibility(gboolean visible);
void power_changed(void);
gboolean repositories_enabled(void);
void repository_changed(const char *name);
gboolean monitoring_repositories(void);
void tick(void);
void complete(Request *request);
void post_result(Request *request);
void arm_timer(int milliseconds);
void redraw(void);
void render(cairo_t *cr, int height);
void pointer(double x, double y, gboolean click);
void scroll_by(double delta);
