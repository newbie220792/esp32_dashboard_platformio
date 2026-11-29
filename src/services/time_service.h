#pragma once
#include <stdint.h>

// NTP + timezone (Asia/Ho_Chi_Minh, TZ_POSIX). Its task waits for Wi-Fi, starts
// SNTP once, and exits; the clock then stays in sync on its own.
void time_service_init();
void time_service_task(void *arg);   // created by app.cpp
bool time_service_synced();          // any task: true once the clock is real
uint32_t time_service_last_sync();
// Local date (UTC+7, TZ_POSIX). False (and nothing written) until NTP has set the clock.
bool time_service_today(int &year, int &month, int &day);   // any task: epoch s of the last SNTP sync, 0 = none yet
