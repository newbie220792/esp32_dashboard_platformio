#include "core/parsers.h"

#include <ArduinoJson.h>
#include <initializer_list>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void copy_str(char *dst, size_t n, const char *src) {
    if (!src) src = "";
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
}

bool is_valid_topic_id(const char *id) {
    if (!id || !*id) return false;
    for (const char *p = id; *p; p++)
        if (*p == '/' || *p == '+' || *p == '#') return false;
    return true;
}

bool mqtt_topic_matches(const char *f, const char *t) {
    while (*f) {
        if (*f == '#') return true;                 // matches the remainder
        if (*f == '+') {
            if (*t == '/' && f[1] == '\0') return false;
            while (*t && *t != '/') t++;            // consume one level
            f++;
        } else {
            if (*f != *t) return false;
            f++;
            t++;
        }
    }
    return *t == '\0';
}

bool parse_pi_stats(const char *json, size_t len, PiStats &out) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) return false;
    out.cpu = doc["cpu"] | 0.0f;
    out.ram = doc["ram"] | 0.0f;
    out.ram_used = doc["ram_used"] | 0.0f;
    out.ram_total = doc["ram_total"] | 0.0f;
    out.temp = doc["temp"] | 0.0f;
    return true;
}

bool parse_services(const char *json, size_t len, ServiceList &out) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    JsonArray arr = doc["services"];
    if (arr.isNull()) return false;

    ServiceList tmp{};
    for (JsonObject s : arr) {
        if (tmp.count >= MAX_SERVICES) break;
        const char *name = s["name"];
        if (!name || !*name) continue;
        ServiceInfo &it = tmp.items[tmp.count++];
        copy_str(it.name, sizeof it.name, name);
        const char *status = s["status"];
        it.running = status && strcmp(status, "running") == 0;
        JsonVariant port = s["port"];
        it.port = port.is<int>() ? port.as<int>() : -1;
    }
    out = tmp;
    return true;
}

SwitchIcon parse_switch_icon(const char *name) {
    if (!name) return SwitchIcon::Bulb;
    if (!strcmp(name, "fan")) return SwitchIcon::Fan;
    if (!strcmp(name, "plug")) return SwitchIcon::Plug;
    if (!strcmp(name, "snow") || !strcmp(name, "ac")) return SwitchIcon::Snow;
    return SwitchIcon::Bulb;
}

static bool parse_on_off(const char *s, size_t len, bool &on) {
    if (len == 2 && !strncmp(s, "ON", 2)) { on = true; return true; }
    if (len == 3 && !strncmp(s, "OFF", 3)) { on = false; return true; }
    return false;
}

bool parse_home_config(const char *json, size_t len, HomeConfig &out) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    JsonArray rooms = doc["rooms"];
    if (rooms.isNull()) return false;

    // HomeConfig is ~5 KB: build in place only after the JSON parsed, so a
    // bad payload never clobbers the caller's copy.
    out.room_count = 0;
    for (JsonObject r : rooms) {
        if (out.room_count >= HOME_MAX_ROOMS) break;
        const char *rid = r["id"];
        if (!is_valid_topic_id(rid)) continue;
        HomeRoom &room = out.rooms[out.room_count++];
        room = HomeRoom{};
        copy_str(room.id, sizeof room.id, rid);
        copy_str(room.name, sizeof room.name, r["name"] | rid);

        for (JsonObject p : r["panels"].as<JsonArray>()) {
            if (room.panel_count >= HOME_MAX_PANELS) break;
            const char *pid = p["id"];
            if (!is_valid_topic_id(pid)) continue;
            HomePanel &panel = room.panels[room.panel_count++];
            copy_str(panel.id, sizeof panel.id, pid);
            copy_str(panel.name, sizeof panel.name, p["name"] | pid);

            uint8_t n = 0;
            for (JsonObject s : p["switches"].as<JsonArray>()) {
                if (n >= HOME_SWITCHES) break;
                HomeSwitch &sw = panel.switches[n];
                sw.present = true;
                sw.id = s["id"] | (n + 1);
                copy_str(sw.name, sizeof sw.name, s["name"] | "");
                sw.icon = parse_switch_icon(s["icon"]);
                const char *st = s["state"] | "OFF";
                bool on = false;
                parse_on_off(st, strlen(st), on);
                sw.on = on;
                n++;
            }
        }
    }
    return true;
}

bool parse_switch_state(const char *topic, const char *payload, size_t len, SwitchState &out) {
    // Expect exactly: home / <room> / <panel> / <id> / state
    char buf[96];
    size_t tl = strlen(topic);
    if (tl >= sizeof buf) return false;
    memcpy(buf, topic, tl + 1);

    char *parts[5];
    int n = 0;
    char *p = buf;
    for (;;) {
        if (n == 5) return false;          // too many segments
        parts[n++] = p;
        char *slash = strchr(p, '/');
        if (!slash) break;
        *slash = '\0';
        p = slash + 1;
    }
    if (n != 5) return false;
    for (int i = 0; i < 5; i++)
        if (!*parts[i]) return false;      // empty segment
    if (strcmp(parts[0], "home") || strcmp(parts[4], "state")) return false;
    if (strlen(parts[1]) >= HOME_ID_LEN || strlen(parts[2]) >= HOME_ID_LEN) return false;

    char *end;
    long id = strtol(parts[3], &end, 10);
    if (*end || id < 0 || id > 65535) return false;

    bool on;
    if (!parse_on_off(payload, len, on)) return false;

    copy_str(out.room, sizeof out.room, parts[1]);
    copy_str(out.panel, sizeof out.panel, parts[2]);
    out.id = (uint16_t)id;
    out.on = on;
    return true;
}

bool build_switch_set_topic(char *buf, size_t buf_len, const char *room, const char *panel, uint16_t id) {
    int n = snprintf(buf, buf_len, "home/%s/%s/%u/set", room, panel, (unsigned)id);
    return n > 0 && (size_t)n < buf_len;
}

WifiFailReason wifi_fail_reason(uint8_t reason, int wl_status) {
    switch (reason) {
    case 201:            // WIFI_REASON_NO_AP_FOUND
        return WifiFailReason::NotFound;
    case 2:              // WIFI_REASON_AUTH_EXPIRE
    case 15:             // WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT
    case 202:            // WIFI_REASON_AUTH_FAIL
    case 204:            // WIFI_REASON_HANDSHAKE_TIMEOUT
        return WifiFailReason::WrongPassword;
    case 0:
        break;
    default:
        return WifiFailReason::ConnectFailed;
    }
    if (wl_status == 1) return WifiFailReason::NotFound;        // WL_NO_SSID_AVAIL
    if (wl_status == 4) return WifiFailReason::ConnectFailed;   // WL_CONNECT_FAILED
    return WifiFailReason::Timeout;
}

const char *wifi_fail_reason_text(WifiFailReason r) {
    switch (r) {
    case WifiFailReason::NotFound:      return "Network not found";
    case WifiFailReason::WrongPassword: return "Wrong password";
    case WifiFailReason::ConnectFailed: return "Connection failed";
    case WifiFailReason::Timeout:       return "Timeout";
    default:                            return "";
    }
}

static bool qr_append(char *buf, size_t buf_len, size_t &pos, const char *s, bool escape) {
    for (; *s; s++) {
        if (escape && strchr("\\;,:\"", *s)) {
            if (pos + 1 >= buf_len) return false;
            buf[pos++] = '\\';
        }
        if (pos + 1 >= buf_len) return false;
        buf[pos++] = *s;
    }
    buf[pos] = '\0';
    return true;
}

// ---------------- Pi 5 REST API ----------------

// Length of the UTF-8 sequence starting with `c` (1 for invalid lead bytes).
static size_t utf8_len(unsigned char c) {
    if (c >= 0xF0 && c <= 0xF4) return 4;
    if (c >= 0xE0) return c <= 0xEF ? 3 : 1;
    if (c >= 0xC2) return 2;
    return 1;
}

static bool put(char *dst, size_t dst_len, size_t &pos, const char *s, size_t n) {
    if (pos + n >= dst_len) return false;   // keep room for the NUL
    memcpy(dst + pos, s, n);
    pos += n;
    return true;
}

void ascii_sanitize(char *dst, size_t dst_len, const char *src) {
    if (!dst || dst_len == 0) return;
    size_t pos = 0;
    dst[0] = '\0';
    if (!src) return;
    for (const unsigned char *p = (const unsigned char *)src; *p;) {
        const unsigned char c = *p;
        bool fits;
        if (c < 0x80) {
            const char ch = (c < 0x20 || c == 0x7F) ? ' ' : (char)c;
            fits = put(dst, dst_len, pos, &ch, 1);
            p++;
        } else {
            size_t n = utf8_len(c);
            for (size_t i = 1; i < n; i++)
                if ((p[i] & 0xC0) != 0x80) { n = i; break; }   // truncated sequence
            if (n == 2 && c == 0xC2 && p[1] == 0xB0) fits = put(dst, dst_len, pos, "\xC2\xB0", 2);   // degree
            else if ((n == 2 && c == 0xC2 && p[1] == 0xB7) ||                                    // middle dot
                     (n == 3 && c == 0xE2 && p[1] == 0x80 && p[2] == 0xA2))                      // bullet
                fits = put(dst, dst_len, pos, "\xE2\x80\xA2", 3);
            else fits = put(dst, dst_len, pos, "?", 1);
            p += n;
        }
        if (!fits) break;
    }
    dst[pos] = '\0';
}

AlertLevel parse_alert_level(const char *s) {
    if (s && !strcmp(s, "critical")) return AlertLevel::Critical;
    if (s && !strcmp(s, "warning")) return AlertLevel::Warning;
    return AlertLevel::Info;
}

bool parse_alerts_summary(const char *json, size_t len, AlertSummary &out) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc["unacked"].is<int>()) return false;
    const int unacked = doc["unacked"];
    out.unacked = (uint16_t)(unacked < 0 ? 0 : unacked > 65535 ? 65535 : unacked);
    const int critical = doc["critical"] | 0;
    out.critical = (uint16_t)(critical < 0 ? 0 : critical > 65535 ? 65535 : critical);
    out.latest_id = doc["latest_id"] | 0u;
    return true;
}

bool parse_alerts(const char *json, size_t len, AlertList &out) {
    // Only the fields we show: smaller document, unknown fields cost nothing.
    JsonDocument filter;
    for (const char *k : {"id", "level", "title", "detail", "ts", "count"}) filter["items"][0][k] = true;

    JsonDocument doc;
    if (deserializeJson(doc, json, len, DeserializationOption::Filter(filter))) return false;
    JsonArray items = doc["items"];
    if (items.isNull()) return false;

    AlertList tmp{};
    for (JsonObject it : items) {
        if (tmp.count >= ALERTS_MAX) break;   // the Pi 5 caps at 10; never trust it
        const char *title = it["title"];
        if (!it["id"].is<uint32_t>() || !title || !*title) continue;
        Alert &a = tmp.items[tmp.count++];
        a.id = it["id"];
        a.level = parse_alert_level(it["level"]);
        ascii_sanitize(a.title, sizeof a.title, title);
        ascii_sanitize(a.detail, sizeof a.detail, it["detail"] | "");
        a.ts = it["ts"] | 0u;
        const int count = it["count"] | 1;
        a.count = (uint16_t)(count < 1 ? 1 : count > 65535 ? 65535 : count);
    }
    out = tmp;
    return true;
}

bool parse_location(const char *json, size_t len, Location &out) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    const char *city = doc["city"];
    if (!city || !*city || !doc["lat"].is<float>() || !doc["lon"].is<float>()) return false;
    const float lat = doc["lat"], lon = doc["lon"];
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return false;
    Location tmp{};
    ascii_sanitize(tmp.city, sizeof tmp.city, city);
    tmp.lat = lat;
    tmp.lon = lon;
    out = tmp;
    return true;
}

void format_age(char *buf, size_t buf_len, uint32_t ts, uint32_t now) {
    if (!buf || buf_len == 0) return;
    buf[0] = '\0';
    if (now < 1704067200u || ts == 0 || ts > now + 60) return;   // clock not set (< 2024) / future
    const uint32_t s = now > ts ? now - ts : 0;
    if (s < 60) snprintf(buf, buf_len, "now");
    else if (s < 3600) snprintf(buf, buf_len, "%u min", (unsigned)(s / 60));
    else if (s < 86400) snprintf(buf, buf_len, "%u h", (unsigned)(s / 3600));
    else snprintf(buf, buf_len, "%u d", (unsigned)(s / 86400));
}

bool build_wifi_qr(char *buf, size_t buf_len, const char *ssid, const char *pass) {
    if (!buf || buf_len == 0) return false;
    size_t pos = 0;
    buf[0] = '\0';
    const bool open = !pass || !*pass;
    return qr_append(buf, buf_len, pos, open ? "WIFI:T:nopass;S:" : "WIFI:T:WPA;S:", false) &&
           qr_append(buf, buf_len, pos, ssid, true) &&
           (open || (qr_append(buf, buf_len, pos, ";P:", false) && qr_append(buf, buf_len, pos, pass, true))) &&
           qr_append(buf, buf_len, pos, ";;", false);
}

// ---------------- System info screen (task 9) ----------------

int rssi_bars(int rssi) {
    if (rssi >= 0) return 0;   // no reading
    if (rssi >= -55) return 4;
    if (rssi >= -65) return 3;
    if (rssi >= -75) return 2;
    if (rssi >= -85) return 1;
    return 0;
}

void format_uptime(char *buf, size_t buf_len, uint64_t s) {
    if (!buf || buf_len == 0) return;
    const unsigned long long d = s / 86400, h = (s % 86400) / 3600, m = (s % 3600) / 60;
    if (d) snprintf(buf, buf_len, "%llud %lluh %llum", d, h, m);
    else if (h) snprintf(buf, buf_len, "%lluh %llum", h, m);
    else snprintf(buf, buf_len, "%llum", m);
}

static const uint64_t kKB = 1024, kMB = 1024 * 1024;

// "%.2f" without trailing zeros: 8.00 -> "8", 7.10 -> "7.1".
static void put_mb(char *buf, size_t buf_len, uint64_t bytes) {
    snprintf(buf, buf_len, "%.2f", (double)bytes / (double)kMB);
    char *dot = strchr(buf, '.');
    if (!dot) return;
    char *end = buf + strlen(buf) - 1;
    while (end > dot && *end == '0') *end-- = '\0';
    if (end == dot) *end = '\0';
}

void format_size(char *buf, size_t buf_len, uint64_t bytes) {
    if (!buf || buf_len == 0) return;
    if (bytes < kMB) {
        snprintf(buf, buf_len, "%llu KB", (unsigned long long)(bytes / kKB));
        return;
    }
    char n[24];
    put_mb(n, sizeof n, bytes);
    snprintf(buf, buf_len, "%s MB", n);
}

void format_size_pair(char *buf, size_t buf_len, uint64_t part, uint64_t total) {
    if (!buf || buf_len == 0) return;
    if (total < kMB) {
        snprintf(buf, buf_len, "%llu / %llu KB", (unsigned long long)(part / kKB),
                 (unsigned long long)(total / kKB));
        return;
    }
    char a[24], b[24];
    put_mb(a, sizeof a, part);
    put_mb(b, sizeof b, total);
    snprintf(buf, buf_len, "%s / %s MB", a, b);
}

// ---------------- photos ----------------

static bool valid_photo_id(const char *id) {
    const size_t n = strlen(id);
    if (n == 0 || n >= PHOTO_ID_LEN) return false;
    for (const char *p = id; *p; p++) {
        const char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    }
    return true;
}

bool parse_photo_list(const char *json, size_t len, PhotoList &out) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    JsonArray items = doc["items"];
    if (items.isNull()) return false;
    static PhotoList tmp;   // ~1.3 KB; callers are single-threaded (photo task / tests)
    tmp = PhotoList{};
    copy_str(tmp.rev, sizeof tmp.rev, doc["rev"] | "");
    for (JsonVariant it : items) {
        if (tmp.count >= PHOTO_MAX_ITEMS) break;
        const char *id = it["id"] | "";
        if (!valid_photo_id(id)) continue;
        copy_str(tmp.ids[tmp.count++], PHOTO_ID_LEN, id);
    }
    out = tmp;
    return true;
}

// ---------------- Calendar screen (task 11) ----------------

static bool is_hhmm(const char *s) {
    return s && strlen(s) == 5 && s[0] >= '0' && s[0] <= '2' && s[1] >= '0' && s[1] <= '9' && s[2] == ':' &&
           s[3] >= '0' && s[3] <= '5' && s[4] >= '0' && s[4] <= '9' && (s[0] - '0') * 10 + (s[1] - '0') < 24;
}

static bool digits(const char *s, int n) {
    for (int i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

// "YYYY-MM" (len 7) or "YYYY-MM-DD" (len 10) with a real month / day.
static bool is_date_key(const char *s, size_t len) {
    if (!s || strlen(s) != len || !digits(s, 4) || s[4] != '-' || !digits(s + 5, 2)) return false;
    const int y = atoi(s), m = (s[5] - '0') * 10 + (s[6] - '0');
    if (m < 1 || m > 12) return false;
    if (len == 7) return true;
    if (s[7] != '-' || !digits(s + 8, 2)) return false;
    const int d = (s[8] - '0') * 10 + (s[9] - '0');
    return d >= 1 && d <= cal_days_in_month(y, m);
}

bool parse_calendar(const char *json, size_t len, CalendarData &out) {
    JsonDocument filter;
    filter["today"] = true;
    filter["month"] = true;
    filter["marked"] = true;
    filter["total"] = true;
    filter["synced_at"] = true;
    filter["events"][0]["start"] = true;
    filter["events"][0]["end"] = true;
    filter["events"][0]["title"] = true;
    filter["events"][0]["all_day"] = true;
    JsonDocument doc;
    if (deserializeJson(doc, json, len, DeserializationOption::Filter(filter))) return false;
    const char *month = doc["month"] | "";
    const char *today = doc["today"] | "";
    JsonArray marked = doc["marked"];
    if (!is_date_key(month, 7) || !is_date_key(today, 10) || marked.isNull()) return false;

    CalendarData tmp{};
    copy_str(tmp.month, sizeof tmp.month, month);
    copy_str(tmp.today, sizeof tmp.today, today);
    for (JsonVariant d : marked) {
        const int day = d | 0;
        if (day >= 1 && day <= 31) tmp.marked_mask |= 1UL << (day - 1);
    }
    for (JsonObject e : doc["events"].as<JsonArray>()) {
        if (tmp.count >= CAL_EVENTS_MAX) break;
        CalEvent &c = tmp.events[tmp.count++];
        c.all_day = e["all_day"] | false;
        const char *s = e["start"] | "", *en = e["end"] | "";
        if (!c.all_day && is_hhmm(s)) copy_str(c.start, sizeof c.start, s);
        if (!c.all_day && is_hhmm(en)) copy_str(c.end, sizeof c.end, en);
        ascii_sanitize(c.title, sizeof c.title, e["title"] | "");
    }
    const int total = doc["total"] | (int)tmp.count;
    tmp.total = (uint16_t)(total < tmp.count ? tmp.count : total > 999 ? 999 : total);
    tmp.synced_at = doc["synced_at"] | 0u;
    out = tmp;
    return true;
}

static bool is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int cal_days_in_month(int year, int month) {
    static const uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    return month == 2 && is_leap(year) ? 29 : kDays[month - 1];
}

// Sakamoto: 0 = Sunday ... 6 = Saturday, shifted to 0 = Monday.
int cal_weekday(int year, int month, int day) {
    static const uint8_t t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) year -= 1;
    const int sun0 = (year + year / 4 - year / 100 + year / 400 + t[month - 1] + day) % 7;
    return (sun0 + 6) % 7;
}

int cal_month_index(int year, int month) { return year * 12 + month - 1; }

void cal_month_from_index(int index, int &year, int &month) {
    year = index / 12;
    month = index % 12 + 1;
}

int cal_lead_days(int year, int month) { return cal_weekday(year, month, 1); }

static const char *const kMonthNames[12] = {"January", "February", "March",     "April",   "May",      "June",
                                            "July",    "August",   "September", "October", "November", "December"};
static const char *const kMonthAbbr[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const char *const kWeekdayAbbr[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};

const char *cal_month_name(int month) { return month >= 1 && month <= 12 ? kMonthNames[month - 1] : ""; }
const char *cal_month_abbr(int month) { return month >= 1 && month <= 12 ? kMonthAbbr[month - 1] : ""; }
const char *cal_weekday_abbr(int weekday) { return weekday >= 0 && weekday <= 6 ? kWeekdayAbbr[weekday] : ""; }

void format_cal_day(char *buf, size_t buf_len, int year, int month, int day) {
    if (!buf || buf_len == 0) return;
    snprintf(buf, buf_len, "%s %d %s", cal_weekday_abbr(cal_weekday(year, month, day)), day, cal_month_abbr(month));
}

void format_cal_month_key(char *buf, size_t buf_len, int year, int month) {
    if (buf && buf_len) snprintf(buf, buf_len, "%04d-%02d", year, month);
}

void format_cal_date_key(char *buf, size_t buf_len, int year, int month, int day) {
    if (buf && buf_len) snprintf(buf, buf_len, "%04d-%02d-%02d", year, month, day);
}
