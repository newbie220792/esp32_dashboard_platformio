#include "ui/screens/screen_calendar.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_config.h"
#include "core/parsers.h"
#include "core/state.h"
#include "services/calendar_service.h"
#include "services/time_service.h"
#include "ui/components/icon_draw.h"
#include "ui/components/overlay.h"
#include "ui/theme.h"

#define LEFT_W      252
#define HEAD_H      28
#define NAV_W       32
#define NAV_HIT     8      // 28 + 2*8 = 44 px touch target
#define WDAY_H      16
#define ROWS        6
#define COLS        7
#define CELL_H      24
#define GRID_H      (ROWS * CELL_H)
#define RIGHT_HEAD  22
#define EVENT_H     40
#define EV_LIST_Y      (RIGHT_HEAD + 2)
#define EV_LIST_H      (CAL_EVENTS_MAX * EVENT_H)

#define COL_RED     COL_STOPPED    // #FF6B6B: Sundays, Offline dot
#define COL_DIM     COL_PILL_OFF   // #3A4656: days of the neighbour months
#define COL_EVENT   COL_TEMP       // #F5A524: event dot

static const lv_color_t kBarColors[4] = {COL_CPU, COL_TEMP, COL_RAM, COL_OK};

static Overlay s_o;
static lv_obj_t *s_scr;
static lv_timer_t *s_timer;
static int s_opens;
static uint32_t s_ver;

// view
static int s_view;           // shown month (cal_month_index)
static int s_cur = -1;       // current month by the ESP32 clock, -1 = clock not set
static int s_today_day;      // day of month when s_cur >= 0
static CalendarState s_st;   // last state drawn

// widgets
static lv_obj_t *s_prev, *s_next, *s_title, *s_grid;
static lv_obj_t *s_date, *s_stale, *s_offline, *s_spinner, *s_msg_box, *s_msg, *s_more;
struct EventRow {
    lv_obj_t *row, *bar, *time, *title;
};
static EventRow s_rows[CAL_EVENTS_MAX];

// grid model, drawn by grid_draw_cb
enum : uint8_t { CELL_OTHER, CELL_DAY, CELL_SUNDAY };
struct Cell {
    uint8_t day, kind;
    bool today, marked;
};
static Cell s_cells[ROWS * COLS];

static const char *const kNum[32] = {"",   "1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",  "9",  "10",
                                     "11", "12", "13", "14", "15", "16", "17", "18", "19", "20", "21",
                                     "22", "23", "24", "25", "26", "27", "28", "29", "30", "31"};

// ---------------- helpers ----------------

static void set_hidden(lv_obj_t *o, bool hidden) {
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// Reads the ESP32 clock. True if the current month / day moved.
static bool clock_update() {
    int y, m, d;
    const int cur = time_service_today(y, m, d) ? cal_month_index(y, m) : -1;
    const int day = cur >= 0 ? d : 0;
    const bool changed = cur != s_cur || day != s_today_day;
    s_cur = cur;
    s_today_day = day;
    return changed;
}

static bool view_is(const char *month_key) {
    int y, m;
    cal_month_from_index(s_view, y, m);
    char key[8];
    format_cal_month_key(key, sizeof key, y, m);
    return strcmp(key, month_key) == 0;
}

// ---------------- left card: month grid ----------------

static void grid_draw_cb(lv_event_t *e) {
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(s_grid, &a);
    const int32_t w = lv_area_get_width(&a);

    lv_draw_rect_dsc_t rect;
    lv_draw_label_dsc_t label;
    for (int i = 0; i < ROWS * COLS; i++) {
        const Cell &c = s_cells[i];
        const int col = i % COLS, row = i / COLS;
        lv_area_t cell = {a.x1 + col * w / COLS, a.y1 + row * CELL_H, a.x1 + (col + 1) * w / COLS - 1,
                          a.y1 + (row + 1) * CELL_H - 1};
        lv_color_t fg = c.kind == CELL_OTHER ? COL_DIM : c.kind == CELL_SUNDAY ? COL_RED : COL_TEXT;
        if (c.today) {   // #3DD6C6 pill, dark text
            lv_draw_rect_dsc_init(&rect);
            rect.bg_color = COL_CPU;
            rect.bg_opa = LV_OPA_COVER;
            rect.radius = 8;
            lv_area_t pill = {cell.x1 + 1, cell.y1 + 1, cell.x2 - 1, cell.y2 - 1};
            lv_draw_rect(layer, &rect, &pill);
            fg = COL_ON_ACCENT;
        }
        lv_draw_label_dsc_init(&label);
        label.font = FONT_S_BOLD;
        label.color = fg;
        label.align = LV_TEXT_ALIGN_CENTER;
        label.text = kNum[c.day <= 31 ? c.day : 0];   // static strings: valid until the draw runs
        lv_area_t text = {cell.x1, cell.y1 + 3, cell.x2, cell.y1 + 17};
        lv_draw_label(layer, &label, &text);
        if (c.marked) {   // 4 px dot at the bottom; today's in the text colour
            lv_draw_rect_dsc_init(&rect);
            rect.bg_color = c.today ? COL_ON_ACCENT : COL_EVENT;
            rect.bg_opa = LV_OPA_COVER;
            rect.radius = LV_RADIUS_CIRCLE;
            const int32_t cx = (cell.x1 + cell.x2) / 2;
            lv_area_t dot = {cx - 2, cell.y2 - 5, cx + 1, cell.y2 - 2};
            lv_draw_rect(layer, &rect, &dot);
        }
    }
}

static void nav_enable(lv_obj_t *b, bool en) {
    if (en) lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    else lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, en ? COL_SW_OFF : COL_PANEL, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), en ? COL_TEXT : COL_DIM, 0);
}

static void grid_build() {
    int y, m;
    cal_month_from_index(s_view, y, m);
    lv_label_set_text_fmt(s_title, "%s %d", cal_month_name(m), y);

    const int lead = cal_lead_days(y, m), dim = cal_days_in_month(y, m);
    int py, pm;
    cal_month_from_index(s_view - 1, py, pm);
    const int prev_dim = cal_days_in_month(py, pm);
    const bool marks = s_st.have_data && view_is(s_st.data.month);
    const bool this_month = s_cur >= 0 && s_view == s_cur;
    for (int i = 0; i < ROWS * COLS; i++) {
        Cell &c = s_cells[i];
        const int d = i - lead + 1;
        c = Cell{};
        if (d < 1) {
            c.day = (uint8_t)(prev_dim + d);
            c.kind = CELL_OTHER;
        } else if (d > dim) {
            c.day = (uint8_t)(d - dim);
            c.kind = CELL_OTHER;
        } else {
            c.day = (uint8_t)d;
            c.kind = i % COLS == COLS - 1 ? CELL_SUNDAY : CELL_DAY;
            c.today = this_month && d == s_today_day;
            c.marked = marks && (s_st.data.marked_mask & (1UL << (d - 1)));
        }
    }
    lv_obj_invalidate(s_grid);

    // +/- CALENDAR_MONTHS around the current month; no reference while the clock is not set
    nav_enable(s_prev, s_cur >= 0 && s_view > s_cur - CALENDAR_MONTHS);
    nav_enable(s_next, s_cur >= 0 && s_view < s_cur + CALENDAR_MONTHS);
}

static void request_view() {
    int y, m;
    cal_month_from_index(s_view, y, m);
    calendar_service_open(s_cur >= 0 ? y : 0, m);   // clock not set: the Pi 5 picks its current month
}

static void nav_cb(lv_event_t *e) {
    const int delta = (int)(intptr_t)lv_event_get_user_data(e);
    const int to = s_view + delta;
    if (s_cur < 0 || to < s_cur - CALENDAR_MONTHS || to > s_cur + CALENDAR_MONTHS) return;
    s_view = to;
    grid_build();   // grid at once from local math; the dots follow the answer
    request_view();
}

static lv_obj_t *nav_button(lv_obj_t *parent, const char *symbol, int delta) {
    lv_obj_t *b = ui_box(parent);
    lv_obj_set_size(b, NAV_W, HEAD_H);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, NAV_HIT);
    lv_obj_t *l = ui_label(b, FONT_M_BOLD, COL_TEXT, symbol);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)delta);
    return b;
}

static void left_card(lv_obj_t *parent) {
    lv_obj_t *card = ui_card(parent, 0);
    lv_obj_set_size(card, LEFT_W, LV_PCT(100));
    lv_obj_set_style_pad_ver(card, 8, 0);
    lv_obj_set_style_pad_hor(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 4, 0);

    lv_obj_t *head = ui_box(card);
    lv_obj_set_size(head, LV_PCT(100), HEAD_H);
    s_prev = nav_button(head, LV_SYMBOL_LEFT, -1);
    lv_obj_align(s_prev, LV_ALIGN_LEFT_MID, 0, 0);
    s_title = ui_label(head, FONT_M_BOLD, COL_TEXT, "");
    lv_obj_center(s_title);
    s_next = nav_button(head, LV_SYMBOL_RIGHT, 1);
    lv_obj_align(s_next, LV_ALIGN_RIGHT_MID, 0, 0);

    // Mo .. Su, same columns as the grid
    lv_obj_t *wd = ui_box(card);
    lv_obj_set_size(wd, LV_PCT(100), WDAY_H);
    static const char *const kWd[COLS] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    const int32_t w = LEFT_W - 2 * 10;
    for (int i = 0; i < COLS; i++) {
        lv_obj_t *l = ui_label(wd, FONT_S, i == COLS - 1 ? COL_RED : COL_MUTED, kWd[i]);
        lv_obj_set_width(l, (i + 1) * w / COLS - i * w / COLS);
        lv_obj_set_pos(l, i * w / COLS, 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }

    // view only: the cells are too small to tap, so the grid takes no input
    s_grid = ui_box(card);
    lv_obj_set_size(s_grid, LV_PCT(100), GRID_H);
    lv_obj_add_event_cb(s_grid, grid_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
}

// ---------------- right card: today ----------------

static void cal_icon_draw_cb(lv_event_t *e) {
    IconCtx c = icon_ctx(e);
    icon_rrect_outline(c, 10, 18, 90, 92, 12, 8, COL_GRAY);
    icon_rrect(c, 10, 18, 90, 40, 8, COL_GRAY);
    icon_line(c, 32, 6, 32, 26, 9, COL_GRAY);
    icon_line(c, 68, 6, 68, 26, 9, COL_GRAY);
    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 3; k++) icon_rrect(c, 24 + k * 20, 52 + r * 20, 36 + k * 20, 62 + r * 20, 2, COL_GRAY);
}

static void right_card(lv_obj_t *parent) {
    lv_obj_t *card = ui_card(parent, 0);
    lv_obj_set_height(card, LV_PCT(100));
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_style_pad_ver(card, 8, 0);
    lv_obj_set_style_pad_hor(card, 12, 0);

    // header: TODAY [stale dot] .............. [Offline] Sun 29 Nov
    lv_obj_t *head = ui_box(card);
    lv_obj_set_size(head, LV_PCT(100), RIGHT_HEAD);
    lv_obj_t *left = ui_box(head);
    lv_obj_set_size(left, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(left, 6, 0);
    lv_obj_align(left, LV_ALIGN_LEFT_MID, 0, 0);
    ui_label(left, FONT_S_BOLD, COL_CPU, "TODAY");
    s_stale = ui_box(left);   // Pi 5 has not synced with Google for over an hour
    lv_obj_set_size(s_stale, 6, 6);
    lv_obj_set_style_radius(s_stale, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_stale, COL_TEMP, 0);
    lv_obj_set_style_bg_opa(s_stale, LV_OPA_COVER, 0);
    set_hidden(s_stale, true);

    lv_obj_t *right = ui_box(head);   // START + RIGHT_MID: see CLAUDE.md (content-sized rows)
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 6, 0);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, 0, 0);
    s_offline = ui_box(right);
    lv_obj_set_size(s_offline, LV_SIZE_CONTENT, 18);
    lv_obj_set_style_radius(s_offline, 9, 0);
    lv_obj_set_style_bg_color(s_offline, COL_TRACK, 0);
    lv_obj_set_style_bg_opa(s_offline, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_offline, 6, 0);
    lv_obj_set_flex_flow(s_offline, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_offline, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_offline, 4, 0);
    lv_obj_t *dot = ui_box(s_offline);
    lv_obj_set_size(dot, 6, 6);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, COL_RED, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    ui_label(s_offline, FONT_S, COL_TEXT, "Offline");
    set_hidden(s_offline, true);
    s_date = ui_label(right, FONT_S, COL_MUTED, "--");

    // up to 4 rows of 40 px: 3 px colour bar, time, title
    for (int i = 0; i < CAL_EVENTS_MAX; i++) {
        EventRow &r = s_rows[i];
        r.row = ui_box(card);
        lv_obj_set_size(r.row, LV_PCT(100), EVENT_H);
        lv_obj_set_pos(r.row, 0, EV_LIST_Y + i * EVENT_H);
        r.bar = ui_box(r.row);
        lv_obj_set_size(r.bar, 3, EVENT_H - 8);
        lv_obj_set_style_radius(r.bar, 2, 0);
        lv_obj_set_style_bg_color(r.bar, kBarColors[i % 4], 0);
        lv_obj_set_style_bg_opa(r.bar, LV_OPA_COVER, 0);
        lv_obj_align(r.bar, LV_ALIGN_LEFT_MID, 0, 0);
        r.time = ui_label(r.row, FONT_S, COL_MUTED, "");
        lv_obj_set_pos(r.time, 10, 3);
        r.title = ui_label(r.row, FONT_M_BOLD, COL_TEXT, "");
        lv_label_set_long_mode(r.title, LV_LABEL_LONG_DOT);
        lv_obj_set_width(r.title, LV_PCT(94));
        lv_obj_set_pos(r.title, 10, 19);
        set_hidden(r.row, true);
    }
    s_more = ui_label(card, FONT_S, COL_MUTED, "");
    lv_obj_set_pos(s_more, 10, EV_LIST_Y + (CAL_EVENTS_MAX - 1) * EVENT_H + 13);
    set_hidden(s_more, true);

    // centred message: icon + "No events today" / "Cannot load" / ...
    s_msg_box = ui_box(card);
    lv_obj_set_size(s_msg_box, LV_PCT(100), EV_LIST_H);
    lv_obj_set_pos(s_msg_box, 0, EV_LIST_Y);
    lv_obj_set_flex_flow(s_msg_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_msg_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_msg_box, 8, 0);
    lv_obj_t *icon = ui_box(s_msg_box);
    lv_obj_set_size(icon, 32, 32);
    lv_obj_add_event_cb(icon, cal_icon_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
    s_msg = ui_label(s_msg_box, FONT_M, COL_GRAY, "");
    set_hidden(s_msg_box, true);

    s_spinner = lv_spinner_create(card);
    lv_obj_set_size(s_spinner, 28, 28);
    lv_spinner_set_anim_params(s_spinner, 1000, 270);
    lv_obj_set_style_arc_width(s_spinner, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_spinner, COL_TRACK, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_spinner, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_spinner, COL_CPU, LV_PART_INDICATOR);
    lv_obj_remove_flag(s_spinner, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_spinner, LV_ALIGN_CENTER, 0, EV_LIST_Y / 2);
    set_hidden(s_spinner, true);
}

static void show_message(const char *text) {
    lv_label_set_text(s_msg, text);
    set_hidden(s_msg_box, false);
}

static void right_draw() {
    char b[24];
    int y = 0, m = 0;
    if (s_cur >= 0) {
        cal_month_from_index(s_cur, y, m);
        format_cal_day(b, sizeof b, y, m, s_today_day);
        lv_label_set_text(s_date, b);
    } else {
        lv_label_set_text(s_date, "--");
    }

    // today's rows only if the Pi 5's "today" is the ESP32's today
    char today_key[11] = "";
    if (s_cur >= 0) format_cal_date_key(today_key, sizeof today_key, y, m, s_today_day);
    const bool rows_ok = s_cur >= 0 && s_st.have_data && strcmp(s_st.data.today, today_key) == 0;

    for (EventRow &r : s_rows) set_hidden(r.row, true);
    set_hidden(s_more, true);
    set_hidden(s_msg_box, true);
    set_hidden(s_spinner, true);
    set_hidden(s_offline, !(s_st.offline && !s_st.not_configured && rows_ok));
    const uint32_t now = (uint32_t)time(nullptr);
    set_hidden(s_stale, !(rows_ok && !s_st.offline && s_st.data.synced_at &&
                          now > s_st.data.synced_at + CALENDAR_STALE_S));

    if (s_st.not_configured) return show_message("Pi 5 API not set");
    if (s_cur < 0) return show_message("Time not synced");
    if (!rows_ok) {
        if (s_st.loading || !s_st.offline) set_hidden(s_spinner, false);   // first answer on its way
        else show_message("Cannot load");
        return;
    }

    const CalendarData &d = s_st.data;
    if (d.total == 0 || d.count == 0) return show_message("No events today");
    // more than 4 today: 3 events + "+N more" (N = total - 3)
    const int shown = d.total > CAL_EVENTS_MAX ? CAL_EVENTS_MAX - 1 : d.count;
    for (int i = 0; i < shown && i < d.count; i++) {
        const CalEvent &ev = d.events[i];
        EventRow &r = s_rows[i];
        if (ev.all_day) lv_label_set_text(r.time, "All day");
        else if (ev.end[0]) lv_label_set_text_fmt(r.time, "%s - %s", ev.start, ev.end);
        else lv_label_set_text(r.time, ev.start[0] ? ev.start : "--");
        lv_label_set_text(r.title, ev.title[0] ? ev.title : "--");
        set_hidden(r.row, false);
    }
    if (d.total > CAL_EVENTS_MAX) {
        lv_label_set_text_fmt(s_more, "+%u more", (unsigned)(d.total - (CAL_EVENTS_MAX - 1)));
        set_hidden(s_more, false);
    }
}

// ---------------- refresh ----------------

static void redraw() {
    grid_build();
    right_draw();
}

// Midnight, NTP sync and month changes, without a state change.
static void timer_cb(lv_timer_t *) {
    const bool had_clock = s_cur >= 0;
    if (!clock_update()) return;
    if (!had_clock && s_cur >= 0) {   // the clock just got set: start from the current month
        s_view = s_cur;
        request_view();
    }
    redraw();
}

// ---------------- lifecycle ----------------

static void log_mem(const char *when) {
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    Serial.printf("[ui] calendar #%d %s: LVGL free %u (used %u%%), internal heap %u\n", s_opens, when,
                  (unsigned)m.free_size, m.used_pct, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

static void after_delete_cb(void *) { log_mem("after close"); }

static void delete_cb(lv_event_t *) {
    if (s_timer) lv_timer_delete(s_timer);
    s_timer = nullptr;
    s_scr = nullptr;
    calendar_service_close();
    lv_async_call(after_delete_cb, nullptr);   // once the children are gone too
}

lv_obj_t *screen_calendar_create(void (*on_back)()) {
    if (s_scr) return s_scr;
    s_opens++;
    log_mem("before open");

    overlay_create(s_o, "Calendar", on_back);
    s_scr = s_o.scr;
    lv_obj_add_event_cb(s_scr, delete_cb, LV_EVENT_DELETE, nullptr);
    lv_obj_set_flex_flow(s_o.content, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_o.content, UI_GAP, 0);
    left_card(s_o.content);
    right_card(s_o.content);

    s_st = state_get_calendar();
    s_ver = state_version(StateGroup::Calendar);
    clock_update();
    if (s_cur >= 0) {
        s_view = s_cur;   // every opening starts at the current month
    } else {   // clock not set: the Pi 5's month if we have it, else the build month
        int y = 0, m = 0;
        if (s_st.have_data && sscanf(s_st.data.month, "%d-%d", &y, &m) == 2 && m >= 1 && m <= 12) {
            s_view = cal_month_index(y, m);
        } else {   // __DATE__ = "Nov 29 2026"
            static const char kMon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
            char mon[4] = {__DATE__[0], __DATE__[1], __DATE__[2], 0};
            const char *p = strstr(kMon, mon);
            s_view = cal_month_index(atoi(__DATE__ + 7), p ? (int)(p - kMon) / 3 + 1 : 1);
        }
    }
    request_view();
    redraw();
    s_timer = lv_timer_create(timer_cb, 1000, nullptr);
    log_mem("built");
    return s_scr;
}

lv_obj_t *screen_calendar_get() { return s_scr; }

void screen_calendar_drop() {
    if (s_scr && s_scr != lv_screen_active()) lv_obj_delete(s_scr);   // delete_cb clears s_scr
}

void screen_calendar_poll() {
    if (!s_scr) return;
    const uint32_t v = state_version(StateGroup::Calendar);
    if (v == s_ver) return;
    s_ver = v;
    s_st = state_get_calendar();
    if (s_cur < 0 && s_st.have_data) {   // no clock yet: follow the Pi 5's month
        int y, m;
        if (sscanf(s_st.data.month, "%d-%d", &y, &m) == 2 && m >= 1 && m <= 12) s_view = cal_month_index(y, m);
    }
    redraw();
}
