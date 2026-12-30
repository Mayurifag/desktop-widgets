#include "desktop.h"
#include <math.h>
#include <pango/pangocairo.h>
#ifdef _WIN32
#include <unicode/ucal.h>
#endif

enum {
    BACKGROUND = 0x191b20,
    TEXT = 0xf2f3f5,
    MUTED = 0xbbbec7,
    HIGHLIGHT = 0xf2bc73,
    ADDED = 0x9ad5ac,
    REMOVED = 0xefaaaa,
    HOVER = 0x303238
};

struct Canvas {
    cairo_t *cr;
    PangoLayout *layout;
    PangoFontDescription *font;
    PangoAttrList *digits;
    int y, viewport;
    Hover hover;
};

typedef struct {
    int x, y, width, height;
    Click click;
    int value;
} Button;

static int offset, maximum;
static GArray *buttons, *details;
static double mouse_x = -1, mouse_y = -1;
static struct {
    int top, height, limit;
    double *position;
} list;

static void color(cairo_t *cr, int rgb) {
    cairo_set_source_rgb(cr, (rgb >> 16) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255.);
}

static void box(cairo_t *cr, int x, int y, int w, int h, int r, int rgb) {
    color(cr, rgb);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static int text(Canvas *c, const char *s, int x, int width, int rgb, gboolean bold, PangoAlignment align) {
    if (!s || !*s || width <= 0) return 0;
    pango_font_description_set_weight(c->font, bold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(c->layout, c->font);
    pango_layout_set_attributes(c->layout, align == PANGO_ALIGN_RIGHT ? c->digits : NULL);
    pango_layout_set_text(c->layout, s, -1);
    pango_layout_set_width(c->layout, width * PANGO_SCALE);
    pango_layout_set_alignment(c->layout, align);
    int w, h;
    pango_layout_get_pixel_size(c->layout, &w, &h);
    color(c->cr, rgb);
    cairo_move_to(c->cr, x, c->y + (18 - h) / 2);
    pango_cairo_show_layout(c->cr, c->layout);
    return w;
}

static void clock_text(const char *zone, char value[8]) {
    g_strlcpy(value, "--:--", 8);
#ifdef _WIN32
    UErrorCode err = U_ZERO_ERROR;
    g_autofree gunichar2 *id = g_utf8_to_utf16(zone, -1, NULL, NULL, NULL);
    if (!id) return;
    UCalendar *cal = ucal_open(id, -1, "en", UCAL_GREGORIAN, &err);
    if (!cal) return;
    int hour = ucal_get(cal, UCAL_HOUR_OF_DAY, &err), minute = ucal_get(cal, UCAL_MINUTE, &err);
    if (U_SUCCESS(err)) g_snprintf(value, 8, "%02d:%02d", hour, minute);
    ucal_close(cal);
#else
    g_autoptr(GTimeZone) tz = g_time_zone_new_identifier(zone);
    if (!tz) return;
    g_autoptr(GDateTime) now = g_date_time_new_now(tz);
    if (now) g_snprintf(value, 8, "%02d:%02d", g_date_time_get_hour(now), g_date_time_get_minute(now));
#endif
}

static gboolean show_detail(Canvas *c, const char *detail) {
    if (!detail || !*detail) return FALSE;
    g_array_append_val(details, c->y);
    if (mouse_x < 0 || mouse_x >= WIDTH || mouse_y < c->y || mouse_y >= c->y + 18) return FALSE;
    text(c, detail, 12, 200, TEXT, FALSE, PANGO_ALIGN_LEFT);
    return TRUE;
}

void draw_pair(Canvas *c, const Row *r) {
    if (!c->cr) {
        c->y += 18;
        return;
    }
    if (!show_detail(c, r->detail)) {
        int right = 212;
        if (r->zone) {
            char clock[8];
            clock_text(r->zone, clock);
            right -= text(c, clock, 168, 44, MUTED, FALSE, PANGO_ALIGN_RIGHT) + 8;
        }
        right -= text(c, r->suffix, 52, right - 52, MUTED, FALSE, PANGO_ALIGN_RIGHT);
        right -= text(c, r->removed, 52, right - 52, REMOVED, FALSE, PANGO_ALIGN_RIGHT);
        int tint = r->highlighted ? HIGHLIGHT : *r->value == '+' ? ADDED : MUTED;
        right -= text(c, r->value, 52, right - 52, tint, FALSE, PANGO_ALIGN_RIGHT);
        text(c, r->label, 12, right - 20, TEXT, FALSE, PANGO_ALIGN_LEFT);
    }
    c->y += 18;
}

void advance(Canvas *c, int height) { c->y += height; }

static gboolean inside(Button b) {
    return mouse_x >= b.x && mouse_x < b.x + b.width && mouse_y >= b.y && mouse_y < b.y + b.height;
}

static void clickable(Canvas *c, int x, int w, Click click, int value) {
    Button b = {x, c->y, w, 21, click, value};
    g_array_append_val(buttons, b);
    if (inside(b)) box(c->cr, x, c->y, w, 21, 4, HOVER);
}

static void avatar(Canvas *c, const Row *r) {
    cairo_save(c->cr);
    cairo_arc(c->cr, 20, c->y + 10, 8, 0, 2 * G_PI);
    if (r->avatar) {
        cairo_clip(c->cr);
        cairo_translate(c->cr, 12, c->y + 2);
        cairo_scale(c->cr, 16. / (double)AVATAR_SIZE, 16. / (double)AVATAR_SIZE);
        cairo_surface_t *image = cairo_image_surface_create_for_data(r->avatar, CAIRO_FORMAT_ARGB32, AVATAR_SIZE,
                                                                     AVATAR_SIZE, AVATAR_SIZE * 4);
        cairo_set_source_surface(c->cr, image, 0, 0);
        cairo_paint(c->cr);
        cairo_surface_destroy(image);
    } else {
        color(c->cr, MUTED);
        cairo_fill(c->cr);
        char initial[7] = {};
        g_unichar_to_utf8(g_unichar_toupper(g_utf8_get_char(r->label)), initial);
        text(c, initial, 12, 16, BACKGROUND, TRUE, PANGO_ALIGN_CENTER);
    }
    cairo_restore(c->cr);
}

void scroll_list(Canvas *c, GPtrArray *rows, guint visible, double *position, Click click) {
    const int step = 21, height = (int)MIN(visible, rows->len) * step;
    if (!c->cr) {
        c->y += height;
        return;
    }
    list.top = c->y;
    list.height = height;
    list.limit = (int)rows->len * step - height;
    list.position = position;
    *position = MIN(*position, list.limit);
    int start = (int)round(*position), bottom = c->y + height;
    cairo_save(c->cr);
    cairo_rectangle(c->cr, 0, c->y, WIDTH, height);
    cairo_clip(c->cr);
    c->y -= start % step;
    guint count = 0;
    for (int i = start / step; c->y < bottom; i++, c->y += step) {
        Row *r = rows->pdata[i];
        int top = MAX(c->y, list.top);
        Button b = {6, top, WIDTH - 12, MIN(bottom, c->y + step) - top, click, i};
        g_array_append_val(buttons, b);
        if (top < c->viewport && top + b.height > 0 && count < G_N_ELEMENTS(c->hover.visible))
            c->hover.visible[count++] = r->url;
        if (inside(b)) {
            box(c->cr, b.x, c->y, b.width, step, 4, HOVER);
            c->hover.url = r->url;
            c->hover.y = top + b.height / 2;
        }
        avatar(c, r);
        int w = text(c, r->value, 144, 68, MUTED, FALSE, PANGO_ALIGN_RIGHT);
        text(c, r->label, 34, 170 - w, TEXT, FALSE, PANGO_ALIGN_LEFT);
    }
    cairo_restore(c->cr);
    c->y = bottom;
}

void toggle(Canvas *c, const Row *r, gboolean on, Click click, int value) {
    if (c->cr) {
        if (click) clickable(c, 6, WIDTH - 12, click, value);
        text(c, r->value, 188, 24, on ? ADDED : MUTED, on, PANGO_ALIGN_RIGHT);
        int w = text(c, r->suffix, 112, 70, MUTED, FALSE, PANGO_ALIGN_RIGHT);
        text(c, r->label, 12, 162 - w, TEXT, TRUE, PANGO_ALIGN_LEFT);
    }
    c->y += 21;
}

void button(Canvas *c, const char *label, int x, int width, gboolean selected, Click click, int value) {
    if (!c->cr) return;
    if (selected) {
        box(c->cr, x, c->y, width, 21, 4, HOVER);
        box(c->cr, x + width / 2 - 7, c->y + 18, 14, 2, 1, TEXT);
    } else if (click) clickable(c, x, width, click, value);
    text(c, label, x, width, selected ? TEXT : MUTED, selected, PANGO_ALIGN_CENTER);
}

void heading(Canvas *c, const char *title, const char *detail) {
    if (c->cr && !show_detail(c, detail)) text(c, title, 12, 200, TEXT, TRUE, PANGO_ALIGN_LEFT);
    c->y += 21;
}

void draw_rows(Canvas *c, GPtrArray *rows, guint first) {
    for (guint i = first; i < rows->len; i++) {
        Row *r = rows->pdata[i];
        if (r->value) draw_pair(c, r);
        else {
            if (i) c->y += 8;
            heading(c, r->label, NULL);
        }
    }
}

static guint card(Canvas *c, guint first) {
    guint i = first;
    do {
        Widget *w = widgets[i++];
        if (!w->rows || !w->rows->len) continue;
        if (w->render) w->render(c, w->rows);
        else draw_rows(c, w->rows, 0);
    } while (i < widget_count && widgets[first]->summary && widgets[i]->summary);
    return i;
}

static Canvas canvas(cairo_t *cr, int viewport) {
    Canvas c = {cr, pango_cairo_create_layout(cr), pango_font_description_new(), pango_attr_list_new(), 0, viewport,
                {}};
    pango_attr_list_insert(c.digits, pango_attr_font_features_new("tnum=1"));
#ifdef __APPLE__
    pango_font_description_set_family(c.font, "system-ui");
    pango_font_description_set_absolute_size(c.font, 11 * PANGO_SCALE);
    pango_context_set_round_glyph_positions(pango_layout_get_context(c.layout), FALSE);
#else
    pango_font_description_set_absolute_size(c.font, 12 * PANGO_SCALE);
#ifdef _WIN32
    pango_font_description_set_family(c.font, "Segoe UI");
#else
    pango_font_description_set_family(c.font, "sans-serif");
#endif
#endif
    pango_layout_set_ellipsize(c.layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(c.layout, TRUE);
    return c;
}

static void release_canvas(Canvas *c) {
    pango_attr_list_unref(c->digits);
    pango_font_description_free(c->font);
    g_object_unref(c->layout);
}

int render_sheet(cairo_t *cr, GPtrArray *rows) {
    if (!rows || !rows->len) return 0;
    Canvas measure = {};
    draw_rows(&measure, rows, 0);
    int height = measure.y + 16;
    if (cr) {
        Canvas c = canvas(cr, height);
        box(cr, 0, 0, WIDTH, height, 8, BACKGROUND);
        c.y = 8;
        draw_rows(&c, rows, 0);
        release_canvas(&c);
    }
    return height;
}

Hover render(cairo_t *cr, int viewport) {
    const guint count = widget_count;
    int heights[count] = {};
    int total = -8;
    for (guint i = 0; i < count;) {
        Canvas measure = {0};
        guint first = i;
        i = card(&measure, first);
        if (!measure.y) continue;
        heights[first] = measure.y + 16;
        total += heights[first] + 8;
    }
    maximum = MAX(0, total - viewport);
    offset = MIN(offset, maximum);
    if (!buttons) buttons = g_array_new(FALSE, FALSE, sizeof(Button));
    g_array_set_size(buttons, 0);
    list.position = NULL;
    if (!details) details = g_array_new(FALSE, FALSE, sizeof(int));
    g_array_set_size(details, 0);
    Canvas c = canvas(cr, viewport);
    c.y = placement.bottom && total < viewport ? viewport - total : -offset;
    for (guint i = 0; i < count; i++) {
        if (!heights[i]) continue;
        int next = c.y + heights[i] + 8;
        if (c.y < viewport && c.y + heights[i] > 0) {
            box(c.cr, 0, c.y, WIDTH, heights[i], 8, BACKGROUND);
            c.y += 8;
            card(&c, i);
        }
        c.y = next;
    }
    release_canvas(&c);
    return c.hover;
}

static int hit(void) {
    if (mouse_x < 0 || mouse_x >= WIDTH || mouse_y < 0) return 0;
    for (guint i = 0; buttons && i < buttons->len; i++)
        if (inside(g_array_index(buttons, Button, i))) return (int)i + 1;
    for (guint i = 0; details && i < details->len; i++) {
        int y = g_array_index(details, int, i);
        if (mouse_y >= y && mouse_y < y + 18) return -(int)i - 1;
    }
    return 0;
}

void pointer(double x, double y, gboolean click) {
    int before = hit();
    mouse_x = x;
    mouse_y = y;
    int after = hit();
    if (after > 0 && click) {
        Button b = g_array_index(buttons, Button, after - 1);
        b.click(b.value);
    }
    if (before != after) redraw();
}

void scroll_by(double delta) {
    if (list.position && list.limit && mouse_x >= 0 && mouse_x < WIDTH && mouse_y >= list.top &&
        mouse_y < list.top + list.height) {
        double pos = CLAMP(*list.position + delta, 0, list.limit);
        if (pos != *list.position) {
            *list.position = pos;
            redraw();
        }
        return;
    }
    int next = CLAMP(offset + (int)round(delta), 0, maximum);
    if (offset == next) return;
    offset = next;
    redraw();
}
