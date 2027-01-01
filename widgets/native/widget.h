#pragma once

#include <glib.h>

typedef struct Widget Widget;
typedef struct Canvas Canvas;
typedef void (*Click)(int value);

typedef struct {
    char *label, *value, *detail, *removed, *suffix, *zone, *url;
    guchar *avatar;
    gboolean highlighted;
} Row;

enum { AVATAR_SIZE = 32, AVATAR_BYTES = AVATAR_SIZE * AVATAR_SIZE * 4 };

#define BYTES_PER_KB 1000
#define BYTES_PER_MB (1000 * BYTES_PER_KB)
#define BYTES_PER_GB (1000 * BYTES_PER_MB)

typedef struct {
    Widget *widget;
    GPtrArray *rows;
    int generation, queued_action, action, result;
} Request;

struct Widget {
    const char *id;
    int ac, battery;
    gboolean clock, power, summary;
    void (*init)(void);
    void (*hide)(void);
    void (*cancel_action)(void);
    void (*load)(GPtrArray *rows);
    void (*on_minute)(GPtrArray *rows, gint64 unix_seconds);
    gboolean (*prepare)(gint64 now);
    void (*collect)(Request *request);
    gboolean (*finish)(Request *request);
    void (*render)(Canvas *canvas, GPtrArray *rows);

    GPtrArray *rows;
    gint64 due;
    gboolean enabled, refresh;
    Request *pending;
    int action;
};

Row *row(GPtrArray *rows, const char *label, const char *value);
gboolean current(const Request *request);
void refresh_widget(Widget *widget, int action);
char *command(const char *directory, const char *const argv[]);
void draw_rows(Canvas *canvas, GPtrArray *rows, guint first);
void draw_pair(Canvas *canvas, const Row *row);
void scroll_list(Canvas *canvas, GPtrArray *rows, guint visible, double *position, Click click);
void heading(Canvas *canvas, const char *title, const char *detail);
void button(Canvas *canvas, const char *label, int x, int width, gboolean selected, Click click, int value);
void toggle(Canvas *canvas, const Row *row, gboolean on, Click click, int value);
void advance(Canvas *canvas, int height);
