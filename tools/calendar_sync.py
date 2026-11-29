"""Google Calendar -> ESP32 Calendar screen (task 11), served by alerts_api.py.

The Pi 5 is the only side that talks to Google; the ESP32 only calls
GET /api/calendar?month=YYYY-MM and never holds a Google secret.

Config (the "calendar" object in the alerts.json config; chmod 600 the file,
it holds the secret ICS addresses / the refresh token, never commit it):

  provider          "ics" (default: secret iCal addresses) or "google_api" (OAuth)
  ics_urls          ["https://calendar.google.com/calendar/ical/.../private-.../basic.ics", ...]
  google            {"client_id", "client_secret", "refresh_token", "calendar_ids": ["primary"]}
  sync_minutes      10
  hide_titles       false   every title becomes "Busy"
  private_as_busy   true    private / confidential events show "Busy"
  hide_declined     true    events you declined are skipped
  self_emails       []      your addresses (ICS: to find your ATTENDEE line)
  cache             JSON file with the last good sync (survives a restart)

Several calendars (several ICS addresses or calendar ids) are merged.

Normalisation (both providers):
  * all times in Asia/Saigon (UTC+7, no DST); floating ICS times count as local
  * cancelled events dropped; declined ones dropped when hide_declined
  * all-day events: all_day=true, every day they span is marked
  * a timed event ending exactly 00:00 does not reach that day
  * titles: diacritics removed (unidecode when installed, else NFKD), other
    non-ASCII -> "?", control characters / newlines -> space, at most 40 chars

Sync runs every sync_minutes over [6 months back, 6 months ahead]; the API reads
the in-memory cache only. On an error the old cache and synced_at stay, and the
next try backs off 1, 2, 4 ... minutes up to sync_minutes.

ICS needs:        pip install icalendar recurring-ical-events   (+ unidecode, optional)
google_api needs: nothing extra (urllib); scope calendar.readonly.
"""
import datetime as dt
import json
import os
import re
import sys
import threading
import time
import unicodedata
import urllib.parse
import urllib.request

TZ = dt.timezone(dt.timedelta(hours=7), "Asia/Saigon")   # Vietnam: UTC+7 all year
WINDOW_MONTHS = 6
TITLE_MAX = 40
EVENTS_MAX = 4
MONTH_RE = re.compile(r"^(\d{4})-(\d{2})$")

DEFAULTS = {
    "provider": "ics",
    "ics_urls": [],
    "google": {},
    "sync_minutes": 10,
    "hide_titles": False,
    "private_as_busy": True,
    "hide_declined": True,
    "self_emails": [],
    "cache": None,
}


def settings(cfg):
    out = dict(DEFAULTS)
    out.update((cfg or {}).get("calendar") or {})
    return out


def enabled(cal_cfg):
    if cal_cfg.get("provider") == "google_api":
        return bool((cal_cfg.get("google") or {}).get("refresh_token"))
    return bool(cal_cfg.get("ics_urls"))


# ---------------------------------------------------------------- months

def month_index(year, month):
    return year * 12 + month - 1


def month_from_index(i):
    return i // 12, i % 12 + 1


def window(today):
    """[first day 6 months back, first day 7 months ahead) as local dates."""
    i = month_index(today.year, today.month)
    y0, m0 = month_from_index(i - WINDOW_MONTHS)
    y1, m1 = month_from_index(i + WINDOW_MONTHS + 1)
    return dt.date(y0, m0, 1), dt.date(y1, m1, 1)


def parse_month(text, today):
    """'YYYY-MM' -> (y, m), None for the current month; ValueError when bad or out of range."""
    if text is None or text == "":
        return today.year, today.month
    m = MONTH_RE.match(text)
    if not m:
        raise ValueError("month must be YYYY-MM")
    y, mo = int(m.group(1)), int(m.group(2))
    if not 1 <= mo <= 12:
        raise ValueError("month must be YYYY-MM")
    if abs(month_index(y, mo) - month_index(today.year, today.month)) > WINDOW_MONTHS:
        raise ValueError("month out of range (6 months either side)")
    return y, mo


# ---------------------------------------------------------------- normalisation

def ascii_title(text):
    text = str(text or "")
    try:
        from unidecode import unidecode
        text = unidecode(text)
    except ImportError:
        text = text.replace("đ", "d").replace("Đ", "D")   # d with stroke has no NFKD form
        text = "".join(c for c in unicodedata.normalize("NFKD", text) if not unicodedata.combining(c))
    text = "".join(c if 32 <= ord(c) < 127 else (" " if ord(c) < 32 or c in "  \x7f" else "?")
                   for c in text)
    text = " ".join(text.split())
    return text[:TITLE_MAX].rstrip()


def to_local(value):
    """date stays a date; aware datetime -> UTC+7; naive (floating) datetime counts as local."""
    if isinstance(value, dt.datetime):
        return value.replace(tzinfo=TZ) if value.tzinfo is None else value.astimezone(TZ)
    return value


def make_event(start, end, title, *, private=False, hide_titles=False, private_as_busy=True):
    """Normalised event dict, or None when it is unusable.

    start/end: date (all-day, end exclusive) or datetime. A missing end means
    one day (all-day) or zero length (timed)."""
    start, end = to_local(start), to_local(end)
    all_day = not isinstance(start, dt.datetime)
    if all_day:
        if end is None or isinstance(end, dt.datetime) or end <= start:
            end = start + dt.timedelta(days=1)
    else:
        if not isinstance(end, dt.datetime) or end < start:
            end = start
    busy = hide_titles or (private and private_as_busy)
    return {"start": start, "end": end, "all_day": all_day,
            "title": "Busy" if busy else (ascii_title(title) or "(no title)")}


def days_spanned(ev):
    """Local dates the event touches (an end at exactly 00:00 does not count)."""
    if ev["all_day"]:
        d, last = ev["start"], ev["end"] - dt.timedelta(days=1)
    else:
        d, end = ev["start"].date(), ev["end"]
        last = end.date()
        if end > ev["start"] and end.time() == dt.time(0, 0):
            last -= dt.timedelta(days=1)
    while d <= last:
        yield d
        d += dt.timedelta(days=1)


def marked_days(events, year, month):
    days = set()
    first = dt.date(year, month, 1)
    for ev in events:
        for d in days_spanned(ev):
            if d.year == year and d.month == month:
                days.add(d.day)
            elif d > first and (d.year, d.month) > (year, month):
                break
    return sorted(days)


def today_events(events, today):
    """(total, first EVENTS_MAX rows) for `today`: all-day first, then by start time."""
    day_start = dt.datetime.combine(today, dt.time(0, 0), TZ)
    day_end = day_start + dt.timedelta(days=1)
    rows = []
    for ev in events:
        if today not in set(days_spanned(ev)):
            continue
        if ev["all_day"]:
            rows.append((0, "", {"start": "", "end": "", "title": ev["title"], "all_day": True}))
            continue
        s, e = max(ev["start"], day_start), min(ev["end"], day_end)
        if s <= day_start and e >= day_end:   # covers the whole day: show it as all-day
            rows.append((0, "", {"start": "", "end": "", "title": ev["title"], "all_day": True}))
            continue
        start = s.strftime("%H:%M")
        end = "" if (e <= s or e >= day_end) else e.strftime("%H:%M")
        rows.append((1, start, {"start": start, "end": end, "title": ev["title"], "all_day": False}))
    rows.sort(key=lambda r: (r[0], r[1], r[2]["title"]))
    return len(rows), [r[2] for r in rows[:EVENTS_MAX]]


# ---------------------------------------------------------------- providers

def _fetch(url, data=None, headers=None, timeout=30):
    req = urllib.request.Request(url, data=data, headers=headers or {"User-Agent": "esp32-dashboard-calendar"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


class IcsProvider:
    """Secret iCal addresses. Recurring events are expanded by recurring_ical_events."""

    def __init__(self, cal_cfg, fetch=_fetch):
        self.cfg = cal_cfg
        self.fetch = fetch

    def events(self, start, end):
        import icalendar
        import recurring_ical_events

        selves = {e.lower() for e in self.cfg.get("self_emails") or []}
        out = []
        for url in self.cfg.get("ics_urls") or []:
            cal = icalendar.Calendar.from_ical(self.fetch(url))
            for comp in recurring_ical_events.of(cal).between(start, end):
                if str(comp.get("STATUS", "")).upper() == "CANCELLED":
                    continue
                if self.cfg.get("hide_declined") and self._declined(comp, selves):
                    continue
                ds = comp.get("DTSTART")
                if ds is None:
                    continue
                s = ds.dt
                de = comp.get("DTEND")
                if de is not None:
                    e = de.dt
                elif comp.get("DURATION") is not None:
                    e = s + comp.get("DURATION").dt
                else:
                    e = None
                private = str(comp.get("CLASS", "PUBLIC")).upper() in ("PRIVATE", "CONFIDENTIAL")
                ev = make_event(s, e, comp.get("SUMMARY", ""), private=private,
                                hide_titles=self.cfg.get("hide_titles"),
                                private_as_busy=self.cfg.get("private_as_busy", True))
                if ev:
                    out.append(ev)
        return out

    @staticmethod
    def _declined(comp, selves):
        att = comp.get("ATTENDEE")
        if att is None or not selves:
            return False
        for a in att if isinstance(att, list) else [att]:
            who = str(a).lower().removeprefix("mailto:")
            if who in selves and str(getattr(a, "params", {}).get("PARTSTAT", "")).upper() == "DECLINED":
                return True
        return False


class GoogleApiProvider:
    """Calendar API v3 with a stored refresh token (scope calendar.readonly).
    singleEvents=true makes Google expand recurring events."""

    TOKEN_URL = "https://oauth2.googleapis.com/token"
    EVENTS_URL = "https://www.googleapis.com/calendar/v3/calendars/{}/events"

    def __init__(self, cal_cfg, fetch=_fetch):
        self.cfg = cal_cfg
        self.g = cal_cfg.get("google") or {}
        self.fetch = fetch

    def _token(self):
        body = urllib.parse.urlencode({
            "client_id": self.g.get("client_id", ""), "client_secret": self.g.get("client_secret", ""),
            "refresh_token": self.g.get("refresh_token", ""), "grant_type": "refresh_token"}).encode()
        return json.loads(self.fetch(self.TOKEN_URL, data=body,
                                     headers={"Content-Type": "application/x-www-form-urlencoded"}))["access_token"]

    @staticmethod
    def _when(obj):
        if "date" in obj:
            return dt.date.fromisoformat(obj["date"])
        return dt.datetime.fromisoformat(obj["dateTime"].replace("Z", "+00:00"))

    def events(self, start, end):
        auth = {"Authorization": "Bearer " + self._token()}
        t0 = dt.datetime.combine(start, dt.time(0, 0), TZ).isoformat()
        t1 = dt.datetime.combine(end, dt.time(0, 0), TZ).isoformat()
        out = []
        for cid in self.g.get("calendar_ids") or ["primary"]:
            page = None
            while True:
                q = {"singleEvents": "true", "orderBy": "startTime", "timeMin": t0, "timeMax": t1,
                     "maxResults": "2500", "showDeleted": "false"}
                if page:
                    q["pageToken"] = page
                url = self.EVENTS_URL.format(urllib.parse.quote(cid, safe="")) + "?" + urllib.parse.urlencode(q)
                data = json.loads(self.fetch(url, headers=auth))
                for it in data.get("items", []):
                    if it.get("status") == "cancelled":
                        continue
                    if self.cfg.get("hide_declined") and any(
                            a.get("self") and a.get("responseStatus") == "declined" for a in it.get("attendees", [])):
                        continue
                    try:
                        s, e = self._when(it["start"]), self._when(it.get("end") or it["start"])
                    except (KeyError, ValueError):
                        continue
                    ev = make_event(s, e, it.get("summary", ""),
                                    private=it.get("visibility") in ("private", "confidential"),
                                    hide_titles=self.cfg.get("hide_titles"),
                                    private_as_busy=self.cfg.get("private_as_busy", True))
                    if ev:
                        out.append(ev)
                page = data.get("nextPageToken")
                if not page:
                    break
        return out


def make_provider(cal_cfg):
    if cal_cfg.get("provider") == "google_api":
        return GoogleApiProvider(cal_cfg)
    return IcsProvider(cal_cfg)


# ---------------------------------------------------------------- cache

def _dump(ev):
    return {"s": ev["start"].isoformat(), "e": ev["end"].isoformat(), "a": ev["all_day"], "t": ev["title"]}


def _load(d):
    conv = dt.date.fromisoformat if d["a"] else dt.datetime.fromisoformat
    return {"start": conv(d["s"]), "end": conv(d["e"]), "all_day": bool(d["a"]), "title": d["t"]}


class CalendarCache:
    """Last good sync. Thread-safe; the HTTP handler only reads it."""

    def __init__(self, path=None, clock=time.time):
        self._lock = threading.Lock()
        self._events = []
        self.synced_at = 0
        self.path = path
        self.clock = clock
        if path:
            try:
                with open(path, encoding="utf-8") as f:
                    data = json.load(f)
                self._events = [_load(d) for d in data.get("events", [])]
                self.synced_at = int(data.get("synced_at", 0))
            except (OSError, ValueError, KeyError, TypeError):
                pass

    def have_data(self):
        return self.synced_at > 0

    def store(self, events):
        events = list(events)
        with self._lock:
            self._events = events
            self.synced_at = int(self.clock())
        if self.path:
            tmp = self.path + ".tmp"
            try:
                with open(tmp, "w", encoding="utf-8") as f:
                    json.dump({"synced_at": self.synced_at, "events": [_dump(e) for e in events]}, f)
                os.replace(tmp, self.path)
            except OSError as e:
                print(f"[calendar] cache write failed: {e}", file=sys.stderr)

    def today(self):
        return dt.datetime.fromtimestamp(self.clock(), TZ).date()

    def payload(self, month_text=None):
        """/api/calendar body. ValueError for a bad / out-of-range month."""
        today = self.today()
        y, m = parse_month(month_text, today)
        with self._lock:
            events, synced = list(self._events), self.synced_at
        total, rows = today_events(events, today)
        return {"today": today.isoformat(), "month": "%04d-%02d" % (y, m), "marked": marked_days(events, y, m),
                "total": total, "events": rows, "synced_at": synced}


# ---------------------------------------------------------------- sync loop

def warn_if_readable(path):
    try:
        if path and os.name == "posix" and os.stat(path).st_mode & 0o077:
            print(f"[calendar] {path} is readable by others: chmod 600 (it holds the calendar secrets)",
                  file=sys.stderr)
    except OSError:
        pass


def sync_once(cache, cal_cfg, provider=None):
    start, end = window(cache.today())
    events = (provider or make_provider(cal_cfg)).events(start, end)
    cache.store(events)
    return len(events)


def sync_loop(cache, load_config, config_path, stop, provider_factory=make_provider):
    warn_if_readable(config_path)
    backoff = 60
    while not stop.is_set():
        cal_cfg = settings(load_config())
        period = max(60, int(cal_cfg.get("sync_minutes") or 10) * 60)
        if not enabled(cal_cfg):
            stop.wait(period)
            continue
        try:
            n = sync_once(cache, cal_cfg, provider_factory(cal_cfg))
            print(f"[calendar] synced {n} events", file=sys.stderr)
            backoff = 60
            stop.wait(period)
        except Exception as e:   # Google / network down: keep the cache and synced_at
            print(f"[calendar] sync failed ({e}); retry in {backoff // 60} min", file=sys.stderr)
            stop.wait(backoff)
            backoff = min(backoff * 2, period)
