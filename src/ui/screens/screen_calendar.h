#pragma once
// Calendar overlay (task 11, artboard 12): month grid (Monday first, always
// 6 rows) + today's events from the Pi 5. Read-only. Opened by tapping the
// clock (status bar, Photos controls); Back returns to the tab left.
// Like System info the screen exists only while shown: screen_calendar_create()
// builds it, leaving deletes it (lv_screen_load_anim auto_del, or
// screen_calendar_drop()). Its 1 s lv_timer lives and dies with it.
#include <lvgl.h>

lv_obj_t *screen_calendar_create(void (*on_back)());   // returns the new lv_screen
lv_obj_t *screen_calendar_get();                       // nullptr when not built
void screen_calendar_drop();   // delete it if it exists and is not the active screen
void screen_calendar_poll();   // redraw on a StateGroup::Calendar change (while built)
