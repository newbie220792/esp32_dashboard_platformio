#include "services/calendar_service.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#include "app_config.h"
#include "core/parsers.h"
#include "core/state.h"
#include "services/pi5_api.h"
#include "services/wifi_service.h"

#define BIT_WAKE    (1 << 0)
#define MAX_WAIT_MS 1000   // while open: notices Wi-Fi coming back

static EventGroupHandle_t s_ev;
static volatile bool s_open = false;
static volatile uint32_t s_want = 0;   // year * 100 + month, 0 = current month (Pi 5 decides)

void calendar_service_init() { s_ev = xEventGroupCreate(); }

void calendar_service_open(int year, int month) {
    s_want = year > 0 ? (uint32_t)(year * 100 + month) : 0;
    s_open = true;
    if (s_ev) xEventGroupSetBits(s_ev, BIT_WAKE);
}

void calendar_service_close() {
    s_open = false;
    if (s_ev) xEventGroupSetBits(s_ev, BIT_WAKE);
}

// ---------------- request (calendar task only) ----------------

static Pi5Api s_api;

static bool fetch(uint32_t want, CalendarData &out) {
    char path[40];
    if (want) snprintf(path, sizeof path, "/api/calendar?month=%04u-%02u", (unsigned)(want / 100), (unsigned)(want % 100));
    else snprintf(path, sizeof path, "/api/calendar");
    String body;
    const int code = pi5_api_get(s_api, path, body);
    if (code != 200) return false;
    if (!parse_calendar(body.c_str(), body.length(), out)) {
        Serial.println("[calendar] bad /api/calendar response");
        return false;
    }
    return true;
}

// ---------------- task ----------------

static bool due(uint32_t at) { return (int32_t)(millis() - at) >= 0; }

void calendar_service_task(void *) {
    bool was_open = false, have_answer = false;
    uint32_t done_want = UINT32_MAX;   // month of the last finished request
    uint32_t next = 0;
    static CalendarData data;          // ~250 B, off the stack
    for (;;) {
        const TickType_t wait = was_open ? pdMS_TO_TICKS(MAX_WAIT_MS) : portMAX_DELAY;
        xEventGroupWaitBits(s_ev, BIT_WAKE, pdTRUE, pdFALSE, wait);

        const bool open = s_open;
        if (!open) {
            if (was_open) {   // free the socket while nobody looks
                s_api.http.end();
                s_api.tcp.stop();
            }
            was_open = false;
            continue;
        }
        if (!was_open) done_want = UINT32_MAX;   // every opening fetches
        was_open = true;

        if (!pi5_api_configured()) {
            state_set_calendar_error(true);
            continue;
        }
        if (!wifi_service_is_connected()) {
            state_set_calendar_error(false);   // grid stays, right card keeps its data + "Offline"
            done_want = UINT32_MAX;            // fetch as soon as the IP is back
            continue;
        }

        const uint32_t want = s_want;
        if (want == done_want && !due(next)) continue;

        state_set_calendar_loading();
        const bool ok = fetch(want, data);
        if (s_want != want || !s_open) {   // the user moved on meanwhile: drop this answer
            done_want = UINT32_MAX;
            xEventGroupSetBits(s_ev, BIT_WAKE);
            continue;
        }
        done_want = want;
        if (ok) {
            state_set_calendar_data(data);
            next = millis() + CALENDAR_REFRESH_MS;
            if (!have_answer) Serial.printf("[calendar] %s: %u events today, %u bytes\n", data.month,
                                            (unsigned)data.total, (unsigned)sizeof data);
            have_answer = true;
        } else {
            state_set_calendar_error(false);
            next = millis() + CALENDAR_RETRY_MS;
        }
    }
}
