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

static const unsigned KiB = 1u << 10, MiB = 1u << 20, GiB = 1u << 30;

typedef struct {
    Widget *widget;
    GPtrArray *rows;
    int generation, action, result;
} Request;

struct Widget {
    const char *id;
    int ac, battery;
    gboolean clock, power, summary;
    void (*init)(void);
    void (*hide)(void);
    void (*load)(GPtrArray *rows);
    void (*on_minute)(GPtrArray *rows, gint64 unix_seconds);
    gboolean (*prepare)(gint64 now);
    void (*collect)(Request *request);
    gboolean (*finish)(Request *request);
    void (*render)(Canvas *canvas, GPtrArray *rows);

    GPtrArray *rows;
    gint64 due;
    gboolean enabled, pending, refresh;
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
