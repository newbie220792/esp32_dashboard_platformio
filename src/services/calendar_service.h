#pragma once
// Calendar screen data (task 11): GET /api/calendar?month=YYYY-MM on the Pi 5,
// which syncs Google Calendar itself (the ESP32 never holds a Google secret).
// Result -> StateGroup::Calendar. Own task, one request at a time, 5 s timeout,
// only while the Calendar screen is open and Wi-Fi has an IP. No LVGL here.
//
//  * open / month change: fetch at once; while open: the shown month again
//    every CALENDAR_REFRESH_MS (CALENDAR_RETRY_MS after an error).
//  * Changing months quickly: a request is never cancelled mid-flight, but an
//    answer for a month that is no longer wanted is dropped and the latest
//    month is fetched right after, so only the last choice is applied.
//  * Errors / no Wi-Fi: the last data stays, `offline` is set.
void calendar_service_init();
void calendar_service_task(void *arg);   // created by app.cpp

// LVGL task; never block. year = 0: "the current month" (no ?month=, the Pi 5
// decides; used while the ESP32 clock is not set yet).
void calendar_service_open(int year, int month);   // screen opened or month changed
void calendar_service_close();                     // screen left: no more requests
