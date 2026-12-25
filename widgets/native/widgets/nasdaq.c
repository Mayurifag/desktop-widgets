#include "widget.h"

enum { OPEN = 9 * 60 + 30, EARLY = 13 * 60, CLOSE = 16 * 60 };

static GTimeZone *eastern;

static void init(void) {
#ifdef _WIN32
    eastern = g_time_zone_new_identifier("Eastern Standard Time");
#else
    eastern = g_time_zone_new_identifier("America/New_York");
#endif
}

static int good_friday(int year) {
    int cycle = year % 19, century = year / 100;
    int correction = (century - (century + 8) / 25 + 1) / 3;
    int moon = (19 * cycle + century - century / 4 - correction + 15) % 30;
    int weekday = (32 + 2 * (century % 4) + 2 * (year % 100 / 4) - moon - year % 4) % 7;
    int leap = (cycle + 11 * moon + 22 * weekday) / 451;
    int easter = moon + weekday - 7 * leap + 114;
    GDate date = {};
    g_date_set_dmy(&date, (GDateDay)(easter % 31 + 1), (GDateMonth)(easter / 31), (GDateYear)year);
    return (int)g_date_get_day_of_year(&date) - 2;
}

static const char *holiday(const GDate *date) {
    GDateMonth month = g_date_get_month(date);
    int day = g_date_get_day(date);
    GDateWeekday weekday = g_date_get_weekday(date);
    int observed = weekday == G_DATE_FRIDAY ? day + 1 : weekday == G_DATE_MONDAY ? day - 1 : day;
    if (month == 1 && (day == 1 || (day == 2 && weekday == G_DATE_MONDAY))) return "New Year’s Day";
    if (month == 1 && weekday == G_DATE_MONDAY && day >= 15 && day <= 21) return "MLK Day";
    if (month == 2 && weekday == G_DATE_MONDAY && day >= 15 && day <= 21) return "Presidents Day";
    if ((month == 3 || month == 4) && weekday == G_DATE_FRIDAY &&
        (int)g_date_get_day_of_year(date) == good_friday(g_date_get_year(date)))
        return "Good Friday";
    if (month == 5 && weekday == G_DATE_MONDAY && day >= 25) return "Memorial Day";
    if (month == 6 && (day == 19 || observed == 19)) return "Juneteenth";
    if (month == 7 && (day == 4 || observed == 4)) return "Independence Day";
    if (month == 9 && weekday == G_DATE_MONDAY && day <= 7) return "Labor Day";
    if (month == 11 && weekday == G_DATE_THURSDAY && day >= 22 && day <= 28) return "Thanksgiving";
    if (month == 12 && (day == 25 || observed == 25)) return "Christmas Day";
    return NULL;
}

static gboolean early_close(const GDate *date) {
    GDateMonth month = g_date_get_month(date);
    int day = g_date_get_day(date);
    return (month == 7 && day == 3) || (month == 12 && day == 24) ||
           (month == 11 && g_date_get_weekday(date) == G_DATE_FRIDAY && day >= 23 && day <= 29);
}

static void countdown(GPtrArray *rows, gboolean open, int minutes) {
    char text[32];
    if (minutes >= 1440)
        g_snprintf(text, sizeof text, "%dd %dh %02dm", minutes / 1440, minutes / 60 % 24, minutes % 60);
    else if (minutes >= 60) g_snprintf(text, sizeof text, "%dh %02dm", minutes / 60, minutes % 60);
    else g_snprintf(text, sizeof text, "%dm", minutes);
    row(rows, open ? "Closes in" : "Opens in", text);
}

static void nasdaq(GPtrArray *rows, gint64 unix_seconds) {
    if (!eastern) {
        row(rows, "Nasdaq", NULL);
        row(rows, "New York time unavailable", "");
        return;
    }
    g_autoptr(GDateTime) utc = g_date_time_new_from_unix_utc(unix_seconds);
    g_autoptr(GDateTime) now = g_date_time_to_timezone(utc, eastern);
    int minute = g_date_time_get_hour(now) * 60 + g_date_time_get_minute(now);
    GDate date = {};
    g_date_set_dmy(&date, (GDateDay)g_date_time_get_day_of_month(now), (GDateMonth)g_date_time_get_month(now),
                   (GDateYear)g_date_time_get_year(now));
    const char *closed = g_date_get_weekday(&date) > G_DATE_FRIDAY ? "Weekend" : holiday(&date);
    int end = early_close(&date) ? EARLY : CLOSE;
    gboolean open = !closed && minute >= OPEN && minute < end;
    const char *status = closed ? closed : end == EARLY ? "Early close" : open ? "Open" : "Closed";
    char title[64];
    g_snprintf(title, sizeof title, "Nasdaq · %s", status);
    row(rows, title, NULL);
    if (closed || minute >= end) {
        do {
            g_date_add_days(&date, 1);
        } while (g_date_get_weekday(&date) > G_DATE_FRIDAY || holiday(&date));
    }
    int target = open ? end : OPEN;
    g_autoptr(GDateTime) event = g_date_time_new(eastern, g_date_get_year(&date), (int)g_date_get_month(&date),
                                                 g_date_get_day(&date), target / 60, target % 60, 0);
    GTimeSpan remaining = g_date_time_difference(event, now);
    countdown(rows, open, (int)((remaining + G_TIME_SPAN_MINUTE - 1) / G_TIME_SPAN_MINUTE));
}

Widget nasdaq_widget = {.id = "nasdaq", .init = init, .on_minute = nasdaq};
