#pragma once

#include <glib.h>

typedef struct Widget Widget;
typedef struct Canvas Canvas;
typedef void (*Click)(int value);

typedef struct {
    char *label, *value, *detail, *removed, *suffix, *zone;
    gboolean highlighted;
} Row;

typedef struct {
    Widget *widget;
    GPtrArray *rows;
    int generation, action, result;
} Request;

struct Widget {
    const char *id;
    int ac, battery;
    gboolean clock, power;
    void (*init)(void);
    void (*hide)(void);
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
void format_size(char out[64], guint64 bytes);
void draw_rows(Canvas *canvas, GPtrArray *rows, guint first);
void draw_pair(Canvas *canvas, const Row *row);
void heading(Canvas *canvas, const char *title, Click click);
void button(Canvas *canvas, const char *label, int x, int width, gboolean selected, Click click, int value);
void advance(Canvas *canvas, int height);
