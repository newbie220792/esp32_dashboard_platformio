"""Tests for calendar_sync.py and GET /api/calendar: python3 -m unittest discover -s tools

Normalisation and the API use a fake provider (no network). The ICS provider
is tested only when icalendar + recurring-ical-events are installed (on the Pi)."""
import datetime as dt
import http.client
import json
import os
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer

import alerts_api as api
import calendar_sync as cs

TOKEN = "test-token-0123456789"
TZ = cs.TZ

try:
    import icalendar  # noqa: F401
    import recurring_ical_events  # noqa: F401
    HAVE_ICS = True
except ImportError:
    HAVE_ICS = False


def at(y, m, d, hh=0, mm=0):
    return dt.datetime(y, m, d, hh, mm, tzinfo=TZ)


def clock_at(y, m, d, hh=12):
    return lambda: at(y, m, d, hh).timestamp()


def ev(start, end, title="x", **kw):
    return cs.make_event(start, end, title, **kw)


class NormaliseTest(unittest.TestCase):
    def test_ascii_title(self):
        self.assertEqual(cs.ascii_title("Họp nhóm Đà Nẵng"), "Hop nhom Da Nang")
        self.assertEqual(cs.ascii_title("a\nb\tc"), "a b c")
        self.assertEqual(len(cs.ascii_title("x" * 80)), 40)
        self.assertNotIn("☃", cs.ascii_title("snow ☃"))

    def test_utc_converted_and_floating_is_local(self):
        e = ev(dt.datetime(2026, 11, 29, 2, 0, tzinfo=dt.timezone.utc), None)
        self.assertEqual(e["start"].hour, 9)
        e = ev(dt.datetime(2026, 11, 29, 9, 0), None)   # floating
        self.assertEqual(e["start"].utcoffset(), dt.timedelta(hours=7))

    def test_private_and_hidden_titles(self):
        self.assertEqual(ev(at(2026, 11, 29, 9), None, "Doctor", private=True)["title"], "Busy")
        self.assertEqual(ev(at(2026, 11, 29, 9), None, "Doctor", private=True, private_as_busy=False)["title"],
                         "Doctor")
        self.assertEqual(ev(at(2026, 11, 29, 9), None, "Standup", hide_titles=True)["title"], "Busy")

    def test_marked_multi_day_and_midnight_end(self):
        events = [
            ev(dt.date(2026, 11, 3), dt.date(2026, 11, 4)),            # all-day, 1 day (end exclusive)
            ev(dt.date(2026, 11, 28), dt.date(2026, 12, 2)),           # all-day across the month end
            ev(at(2026, 11, 10, 22), at(2026, 11, 12, 0)),             # ends exactly 00:00: not the 12th
            ev(at(2026, 10, 31, 20), at(2026, 11, 1, 1)),              # starts in October
        ]
        self.assertEqual(cs.marked_days(events, 2026, 11), [1, 3, 10, 11, 28, 29, 30])
        self.assertEqual(cs.marked_days(events, 2026, 12), [1])
        self.assertEqual(cs.marked_days(events, 2026, 10), [31])

    def test_today_order_all_day_first_and_total(self):
        today = dt.date(2026, 11, 29)
        events = [
            ev(at(2026, 11, 29, 11, 30), None, "Dentist"),
            ev(at(2026, 11, 29, 9), at(2026, 11, 29, 9, 30), "Team standup"),
            ev(dt.date(2026, 11, 29), None, "Birthday"),
            ev(at(2026, 11, 28, 20), at(2026, 11, 29, 10), "Night shift"),   # started yesterday
            ev(at(2026, 11, 29, 22), at(2026, 11, 30, 2), "Late"),            # ends tomorrow
            ev(at(2026, 11, 30, 9), None, "Tomorrow"),
        ]
        total, rows = cs.today_events(events, today)
        self.assertEqual(total, 5)
        self.assertEqual(len(rows), 4)
        self.assertEqual(rows[0], {"start": "", "end": "", "title": "Birthday", "all_day": True})
        self.assertEqual(rows[1], {"start": "00:00", "end": "10:00", "title": "Night shift", "all_day": False})
        self.assertEqual(rows[2], {"start": "09:00", "end": "09:30", "title": "Team standup", "all_day": False})
        self.assertEqual(rows[3], {"start": "11:30", "end": "", "title": "Dentist", "all_day": False})

    def test_whole_day_timed_event_counts_as_all_day(self):
        total, rows = cs.today_events([ev(at(2026, 11, 28, 8), at(2026, 11, 30, 8), "Trip")], dt.date(2026, 11, 29))
        self.assertEqual((total, rows[0]["all_day"]), (1, True))

    def test_month_range(self):
        today = dt.date(2026, 11, 29)
        self.assertEqual(cs.parse_month("", today), (2026, 11))
        self.assertEqual(cs.parse_month("2027-05", today), (2027, 5))
        self.assertEqual(cs.parse_month("2026-05", today), (2026, 5))
        for bad in ("2027-06", "2026-04", "2026-13", "26-11", "2026-1"):
            with self.assertRaises(ValueError):
                cs.parse_month(bad, today)
        self.assertEqual(cs.window(today), (dt.date(2026, 5, 1), dt.date(2027, 6, 1)))


class FakeProvider:
    def __init__(self, events=None, error=None):
        self.ev, self.error, self.calls = events or [], error, []

    def events(self, start, end):
        self.calls.append((start, end))
        if self.error:
            raise self.error
        return list(self.ev)


class CacheTest(unittest.TestCase):
    def test_payload_and_persistence(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "cal.json")
            c = cs.CalendarCache(path, clock=clock_at(2026, 11, 29))
            self.assertFalse(c.have_data())
            cs.sync_once(c, cs.settings({}), FakeProvider([ev(at(2026, 11, 29, 9), at(2026, 11, 29, 9, 30), "Standup"),
                                                           ev(dt.date(2026, 11, 3), None, "Holiday")]))
            p = c.payload("2026-11")
            self.assertEqual((p["today"], p["month"], p["marked"], p["total"]), ("2026-11-29", "2026-11", [3, 29], 1))
            self.assertEqual(p["events"][0]["start"], "09:00")
            self.assertGreater(p["synced_at"], 0)
            again = cs.CalendarCache(path, clock=clock_at(2026, 11, 29))   # restart: cache is read back
            self.assertEqual(again.payload("2026-11"), p)

    def test_failed_sync_keeps_cache_and_synced_at(self):
        c = cs.CalendarCache(None, clock=clock_at(2026, 11, 29))
        cs.sync_once(c, cs.settings({}), FakeProvider([ev(dt.date(2026, 11, 3), None)]))
        before = c.synced_at
        with self.assertRaises(OSError):
            cs.sync_once(c, cs.settings({}), FakeProvider(error=OSError("google down")))
        self.assertEqual((c.synced_at, c.payload("2026-11")["marked"]), (before, [3]))


class HttpTest(unittest.TestCase):
    def setUp(self):
        self.cal = cs.CalendarCache(None, clock=clock_at(2026, 11, 29))
        self.srv = ThreadingHTTPServer(("127.0.0.1", 0),
                                       api.make_handler(api.AlertStore(":memory:"), TOKEN, None, None, self.cal))
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()

    def get(self, path, token=TOKEN):
        c = http.client.HTTPConnection("127.0.0.1", self.srv.server_address[1], timeout=5)
        c.request("GET", path, headers={"Authorization": "Bearer " + token} if token else {})
        r = c.getresponse()
        out = r.status, json.loads(r.read())
        c.close()
        return out

    def test_calendar_endpoint(self):
        self.assertEqual(self.get("/api/calendar")[0], 503)   # never synced
        events = [ev(at(2026, 11, 29, h), None, "E%d" % h) for h in range(8, 14)]
        cs.sync_once(self.cal, cs.settings({}), FakeProvider(events))
        code, body = self.get("/api/calendar?month=2026-11")
        self.assertEqual((code, body["total"], len(body["events"]), body["marked"]), (200, 6, 4, [29]))
        self.assertLess(len(json.dumps(body)), 2048)
        code, body = self.get("/api/calendar")
        self.assertEqual((code, body["month"]), (200, "2026-11"))
        self.assertEqual(self.get("/api/calendar?month=2027-12")[0], 400)
        self.assertEqual(self.get("/api/calendar?month=nope")[0], 400)
        self.assertEqual(self.get("/api/calendar", token=None)[0], 401)


@unittest.skipUnless(HAVE_ICS, "icalendar / recurring-ical-events not installed")
class IcsTest(unittest.TestCase):
    ICS = b"""BEGIN:VCALENDAR
VERSION:2.0
PRODID:test
BEGIN:VEVENT
UID:weekly
DTSTART:20261102T020000Z
DTEND:20261102T023000Z
RRULE:FREQ=WEEKLY;COUNT=5
SUMMARY:H\xe1\xbb\x8dp tu\xe1\xba\xa7n
END:VEVENT
BEGIN:VEVENT
UID:gone
DTSTART:20261110T020000Z
DTEND:20261110T030000Z
STATUS:CANCELLED
SUMMARY:Cancelled
END:VEVENT
BEGIN:VEVENT
UID:trip
DTSTART;VALUE=DATE:20261127
DTEND;VALUE=DATE:20261130
SUMMARY:Trip
CLASS:PRIVATE
END:VEVENT
BEGIN:VEVENT
UID:declined
DTSTART:20261112T020000Z
DTEND:20261112T030000Z
SUMMARY:Declined
ATTENDEE;PARTSTAT=DECLINED:mailto:me@example.com
END:VEVENT
END:VCALENDAR
"""

    def test_ics_provider(self):
        cfg = cs.settings({"calendar": {"ics_urls": ["x"], "self_emails": ["me@example.com"]}})
        p = cs.IcsProvider(cfg, fetch=lambda url, **kw: self.ICS)
        events = p.events(dt.date(2026, 11, 1), dt.date(2026, 12, 1))
        self.assertEqual(cs.marked_days(events, 2026, 11), [2, 9, 16, 23, 27, 28, 29, 30])
        titles = {e["title"] for e in events}
        self.assertEqual(titles, {"Hop tuan", "Busy"})


if __name__ == "__main__":
    unittest.main()
