#!/usr/bin/env python3
"""Tests of the provider peak/off-peak calculator
(skynet/tools/peak_hours.py - the timer and the schedule checks of the
coordinator's peak-hours regulation,
skills/profiles/coordinator/SKILL.md, `@anchor:coordinator-profile-peak-hours`).

Pinned: the documented schedules only - zai is peak Mon-Fri 06:00-10:00
UTC, the weekend off-peak all day, holidays not taken into account;
deepseek is peak Mon-Fri 01:00-04:00 and 06:00-10:00 UTC, weekends and
the Chinese public holidays off-peak (the confirmed 2027 dates), an
unknown holiday year is an error instead of a silent weekends-only
answer; the boundary minute carries its state; a naive argument means
UTC and a non-UTC aware one is converted; the timer sleeps in chunks, a
chunk never runs past the flip, and the both-provider timer waits for
the slowest provider; the pre-peak timer waits until the end of the
nearest continuous interval in which at least one selected provider is
in peak - the current interval when peak (walked past every flip of the
providers in peak), otherwise the interval from the nearest peak
opening - including a pre-peak start (2027-01-06 05:30 UTC), a weekend
start ending at the Monday deepseek window (04:00, before zai's
06:00-10:00), a deepseek-only peak ending at its own window, the
mismatched Spring-Festival schedules (2027-02-08 05:30 both -> 10:00 of
the same day, not the post-holiday deepseek window) and an unknown
holiday year raising. The cases, named for the checks at the bottom:
test_window_boundaries_weekday, test_seconds_of_a_boundary_minute,
test_weekend_is_offpeak_for_both, test_deepseek_holidays_2027,
test_zai_ignores_holidays, test_seconds_until_offpeak,
test_seconds_until_peak_end, test_peak_end_mismatched_holiday_schedules,
test_next_change_within_a_day,
test_next_change_over_a_weekend,
test_next_change_over_a_holiday_cluster,
test_timer_sleeps_in_chunks, test_both_provider_timer_waits_for_the_slowest,
test_sleep_until_peak_end, test_peak_end_unknown_year_is_an_error,
test_non_utc_aware_argument, test_naive_argument_means_utc,
test_unknown_holiday_year_is_an_error, test_status_output.
Run: python3 -m pytest skynet/tools/test_peak_hours.py -q"""

import datetime as dt
import importlib.util
import os

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "peak_hours_under_test", os.path.join(_here, "peak_hours.py"))
ph = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ph)


def utc(*args):
    return dt.datetime(*args, tzinfo=dt.timezone.utc)


def local(year, month, day, hour, minute=0, second=0):
    return utc(year, month, day, hour, minute, second)


class FakeClock:
    """A waking timer: sleep() advances the fake clock by the chunk."""

    def __init__(self, start):
        self.moment = start
        self.chunks = []

    def now(self):
        return self.moment

    def sleep(self, seconds):
        self.chunks.append(seconds)
        self.moment += dt.timedelta(seconds=seconds)


# Wednesday, a plain weekday with no holidays around.
WED = local(2027, 1, 6, 0, 0)


def test_window_boundaries_weekday():
    cases = [
        (0, 59, False, False),   # 00:59 - before the deepseek morning window
        (1, 0, False, True),     # 01:00 - deepseek's first window opens
        (3, 59, False, True),
        (4, 0, False, False),    # 04:00 - deepseek's first window closes
        (5, 59, False, False),
        (6, 0, True, True),      # 06:00 - both windows open
        (9, 59, True, True),
        (10, 0, False, False),   # 10:00 - both windows close
    ]
    for hour, minute, zai, deepseek in cases:
        moment = WED.replace(hour=hour, minute=minute)
        assert ph.is_peak("zai", moment) is zai, moment
        assert ph.is_peak("deepseek", moment) is deepseek, moment


def test_seconds_of_a_boundary_minute():
    # The state belongs to the whole minute: 06:00:59 stays peak,
    # 05:59:59 stays off-peak.
    assert ph.is_peak("zai", WED.replace(hour=6, second=59)) is True
    assert ph.is_peak("zai", WED.replace(hour=5, minute=59, second=59)) is False
    assert (ph.seconds_until_offpeak("zai", WED.replace(hour=9, minute=59,
                                                        second=59)) == 1)


def test_weekend_is_offpeak_for_both():
    saturday = local(2027, 1, 9, 0)
    sunday = local(2027, 1, 10, 0)
    for weekend_day in (saturday, sunday):
        for hour in (1, 6, 8):
            moment = weekend_day.replace(hour=hour)
            assert ph.is_peak("zai", moment) is False, moment
            assert ph.is_peak("deepseek", moment) is False, moment


def test_deepseek_holidays_2027():
    # One weekday inside every confirmed 2027 holiday range (the State
    # Council notice published 2026-11-05): deepseek is off-peak at the
    # peak hours, zai is peak as on any weekday.
    holiday_weekdays = [
        (2027, 1, 1),    # New Year, Fri
        (2027, 2, 8),    # Spring Festival (Feb 5-13), Mon
        (2027, 2, 12),   # Spring Festival, Fri
        (2027, 4, 5),    # Qingming (Apr 3-5), Mon
        (2027, 5, 4),    # Labour Day (May 1-5), Tue
        (2027, 6, 9),    # Duanwu, Wed
        (2027, 9, 15),   # Zhongqiu, Wed
        (2027, 10, 6),   # National Day (Oct 1-7), Wed
    ]
    for year, month, day in holiday_weekdays:
        for hour in (1, 6, 9):
            moment = local(year, month, day, hour)
            assert ph.is_peak("deepseek", moment) is False, moment
    for year, month, day in holiday_weekdays:
        for hour in (6, 9):  # inside zai's own window
            moment = local(year, month, day, hour)
            assert ph.is_peak("zai", moment) is True, moment
    # The adjacent non-holiday weekdays stay peak.
    for moment in (local(2027, 1, 4, 6),    # Mon after the New Year days
                   local(2027, 2, 16, 1),   # Tue after the cluster + weekend
                   local(2027, 10, 8, 6)):  # Fri right after the National Day
        assert ph.is_peak("deepseek", moment) is True, moment


def test_zai_ignores_holidays():
    # The Z.ai docs mention no holidays: a weekend inside a holiday
    # cluster is still off-peak, the weekdays still peak.
    assert ph.is_peak("zai", local(2027, 2, 6, 6)) is False   # Saturday
    assert ph.is_peak("zai", local(2027, 2, 8, 6)) is True    # Monday


def test_seconds_until_offpeak():
    assert ph.seconds_until_offpeak("zai", WED.replace(hour=6)) == 4 * 3600
    assert ph.seconds_until_offpeak("deepseek", WED.replace(hour=1)) == 3 * 3600
    assert ph.seconds_until_offpeak(
        "zai", WED.replace(hour=9, minute=59, second=30)) == 30
    # Off-peak answers 0 at once - both providers and a holiday Monday.
    assert ph.seconds_until_offpeak("zai", WED.replace(hour=12)) == 0
    assert ph.seconds_until_offpeak("deepseek", WED.replace(hour=5)) == 0
    assert ph.seconds_until_offpeak(
        "deepseek", local(2027, 2, 8, 6)) == 0
    assert ph.seconds_until_offpeak("zai", local(2027, 2, 8, 6)) == 4 * 3600


def test_seconds_until_peak_end():
    # Wed 05:30, before the 06:00-10:00 window: both providers are off-peak
    # but the pre-peak timer waits for the upcoming window's end at 10:00.
    before = WED.replace(hour=5, minute=30)
    assert ph.seconds_until_peak_end(("zai", "deepseek"), before) \
        == 4 * 3600 + 1800
    # During the common peak window: its end.
    peak = WED.replace(hour=7)
    assert ph.seconds_until_peak_end(("zai", "deepseek"), peak) == 3 * 3600
    # Inside a deepseek-only peak: the end of its own window - the union
    # interval closes at 04:00, the zai window of the same day opens later.
    assert ph.seconds_until_peak_end(("deepseek",),
                                     WED.replace(hour=2)) == 2 * 3600
    # Off-peak before deepseek's first window and between its two windows:
    # the nearest continuous interval with deepseek in peak.
    assert ph.seconds_until_peak_end(
        ("deepseek",), WED.replace(hour=0, minute=30)) == 3 * 3600 + 1800
    assert ph.seconds_until_peak_end(
        ("zai",), WED.replace(hour=0, minute=30)) == 9 * 3600 + 1800
    assert ph.seconds_until_peak_end(
        ("deepseek",), WED.replace(hour=4, minute=30)) == 5 * 3600 + 1800
    # Before a weekend: the nearest Monday interval is deepseek's
    # 01:00-04:00, which closes before zai's 06:00-10:00 opens - both
    # providers wait out the same 01:00-04:00 interval.
    friday_noon = local(2027, 1, 8, 12)
    assert (ph.seconds_until_peak_end(("deepseek",), friday_noon)
            == 64 * 3600)
    assert (ph.seconds_until_peak_end(("zai",), friday_noon)
            == 70 * 3600)
    assert (ph.seconds_until_peak_end(("zai", "deepseek"), friday_noon)
            == 64 * 3600)
    saturday_noon = local(2027, 1, 9, 12)
    assert (ph.seconds_until_peak_end(("deepseek",), saturday_noon)
            == 40 * 3600)
    assert (ph.seconds_until_peak_end(("zai",), saturday_noon)
            == 46 * 3600)
    assert (ph.seconds_until_peak_end(("zai", "deepseek"), saturday_noon)
            == 40 * 3600)


def test_peak_end_mismatched_holiday_schedules():
    # Spring Festival (deepseek off-peak Feb 5-13, zai keeps its Mon-Fri
    # windows): Mon 2027-02-08 05:30 both providers are off-peak, and the
    # nearest interval with anyone in peak is zai's 06:00-10:00 of the
    # same day - the timer must not sit out the whole holiday gap until
    # the first post-holiday deepseek window (Tue 2027-02-16).
    moment = local(2027, 2, 8, 5, 30)
    assert ph.is_peak("zai", moment) is False
    assert ph.is_peak("deepseek", moment) is False
    assert ph._union_peak_end(("zai", "deepseek"), moment) \
        == local(2027, 2, 8, 10)
    assert ph.seconds_until_peak_end(("zai", "deepseek"), moment) \
        == 4 * 3600 + 1800
    # Inside the same interval (zai-only peak, deepseek on holiday): it
    # still ends at 10:00.
    assert ph.seconds_until_peak_end(("zai", "deepseek"),
                                     local(2027, 2, 8, 7)) == 3 * 3600
    # deepseek alone sits out the cluster: the range ends Sat Feb 13, so
    # its next peak is the Mon 2027-02-15 01:00-04:00 window - 6 days
    # 22.5 h after the same Monday 05:30 (the wait the union timer saves
    # for the both-provider case).
    assert ph._union_peak_end(("deepseek",), moment) \
        == local(2027, 2, 15, 4)
    assert ph.seconds_until_peak_end(("deepseek",), moment) == 599400


def test_next_change_within_a_day():
    assert ph.next_change("zai", WED.replace(hour=7)) == WED.replace(hour=10)
    assert ph.next_change("zai", WED.replace(hour=6)) == WED.replace(hour=10)
    assert (ph.next_change("deepseek", WED.replace(hour=1))
            == WED.replace(hour=4))
    assert (ph.next_change("deepseek", WED.replace(hour=4))
            == WED.replace(hour=6))
    assert (ph.next_change("deepseek", WED.replace(hour=10))
            == local(2027, 1, 7, 1))
    # Exactly at the flip: the state is already the new one, the next
    # change is the following flip, not the same instant.
    assert (ph.next_change("zai", WED.replace(hour=10))
            == local(2027, 1, 7, 6))


def test_next_change_over_a_weekend():
    friday_evening = local(2027, 1, 8, 10)  # after the Friday window
    assert (ph.next_change("zai", friday_evening)
            == local(2027, 1, 11, 6))
    assert (ph.next_change("deepseek", friday_evening)
            == local(2027, 1, 11, 1))
    assert (ph.next_change("zai", local(2027, 1, 9, 12))
            == local(2027, 1, 11, 6))
    assert (ph.next_change("deepseek", local(2027, 1, 9, 12))
            == local(2027, 1, 11, 1))


def test_next_change_over_a_holiday_cluster():
    # Spring Festival: Fri 2027-02-12 is a holiday, then the weekend; the
    # next deepseek peak is Mon 2027-02-15.
    assert (ph.next_change("deepseek", local(2027, 2, 11, 10))
            == local(2027, 2, 15, 1))
    # National Day: Thu 2027-09-30 10:00 -> Fri 2027-10-08 01:00, the
    # longest known gap (~7.6 days) - within the scan horizon.
    assert (ph.next_change("deepseek", local(2027, 9, 30, 10))
            == local(2027, 10, 8, 1))
    # Z.ai knows no holidays: the Friday of the National Day stays peak.
    assert (ph.next_change("zai", local(2027, 9, 30, 10))
            == local(2027, 10, 1, 6))


def test_timer_sleeps_in_chunks():
    # Wed 02:00: deepseek peak until 04:00 (7200 s), zai already
    # off-peak; a 3600 s chunk splits the wait in two and never runs
    # past the flip.
    clock = FakeClock(WED.replace(hour=2))
    slept = ph.sleep_until_offpeak(("deepseek",), chunk_seconds=3600,
                                   now_fn=clock.now, sleep=clock.sleep)
    assert clock.chunks == [3600, 3600]
    assert slept == 7200
    assert clock.moment == WED.replace(hour=4)
    # A chunk larger than the wait is cut to the wait.
    clock = FakeClock(WED.replace(hour=3, minute=30))
    ph.sleep_until_offpeak(("deepseek",), chunk_seconds=10_000,
                           now_fn=clock.now, sleep=clock.sleep)
    assert clock.chunks == [1800]


def test_both_provider_timer_waits_for_the_slowest():
    # Wed 09:00: both providers leave the peak at 10:00 - one chunk of
    # 3600 s serves both; zai alone would be enough at 06:00-10:00, so
    # the equal-window case pins the "wait for every provider" rule.
    clock = FakeClock(WED.replace(hour=9))
    ph.sleep_until_offpeak(("zai", "deepseek"), chunk_seconds=3600,
                           now_fn=clock.now, sleep=clock.sleep)
    assert clock.chunks == [3600]
    assert ph.is_peak("zai", clock.moment) is False
    assert ph.is_peak("deepseek", clock.moment) is False


def test_sleep_until_peak_end():
    # Wed 05:30 before the 06:00-10:00 window: the pre-peak timer waits
    # until 10:00 (16200 s), while sleep-until-offpeak returns at once.
    clock = FakeClock(WED.replace(hour=5, minute=30))
    slept = ph.sleep_until_peak_end(("zai", "deepseek"), chunk_seconds=3600,
                                    now_fn=clock.now, sleep=clock.sleep)
    assert clock.chunks == [3600, 3600, 3600, 3600, 1800]
    assert slept == 4 * 3600 + 1800
    assert clock.moment == WED.replace(hour=10)
    offpeak_clock = FakeClock(WED.replace(hour=5, minute=30))
    assert ph.sleep_until_offpeak(("zai", "deepseek"), chunk_seconds=3600,
                                  now_fn=offpeak_clock.now,
                                  sleep=offpeak_clock.sleep) == 0
    assert offpeak_clock.chunks == []
    # The deadline is fixed at the start: deepseek alone at Fri 12:00
    # stops at the end of the nearest interval with it in peak (Mon 04:00,
    # its own 01:00-04:00 window), not at a later one.
    clock = FakeClock(local(2027, 1, 8, 12))
    slept = ph.sleep_until_peak_end(("deepseek",), chunk_seconds=100_000,
                                    now_fn=clock.now, sleep=clock.sleep)
    assert slept == 64 * 3600
    assert clock.moment == local(2027, 1, 11, 4)
    # Both providers before a weekend: the nearest continuous union
    # interval is deepseek's Monday 01:00-04:00 - it closes before zai's
    # 06:00-10:00 opens, so the wait ends Mon 04:00, not at 10:00.
    clock = FakeClock(local(2027, 1, 8, 12))
    slept = ph.sleep_until_peak_end(("zai", "deepseek"),
                                    chunk_seconds=100_000,
                                    now_fn=clock.now, sleep=clock.sleep)
    assert clock.chunks == [100_000, 100_000, 30_400]
    assert slept == 64 * 3600
    assert clock.moment == local(2027, 1, 11, 4)
    # The mismatched-holiday case end to end: Mon 2027-02-08 05:30 with
    # deepseek on Spring Festival - one wait to zai's 10:00 close, not a
    # week of available time thrown away.
    clock = FakeClock(local(2027, 2, 8, 5, 30))
    slept = ph.sleep_until_peak_end(("zai", "deepseek"), chunk_seconds=3600,
                                    now_fn=clock.now, sleep=clock.sleep)
    assert clock.chunks == [3600, 3600, 3600, 3600, 1800]
    assert slept == 4 * 3600 + 1800
    assert clock.moment == local(2027, 2, 8, 10)


def test_peak_end_unknown_year_is_an_error():
    # 2028 holidays are unconfirmed: an off-peak deepseek peak-end query
    # must raise instead of silently answering as if there were no holidays.
    try:
        ph.seconds_until_peak_end(("deepseek",), local(2028, 6, 7, 5))
    except ValueError:
        pass
    else:
        raise AssertionError("an unknown holiday year must raise")
    try:
        ph.sleep_until_peak_end(("deepseek",), chunk_seconds=3600,
                                now_fn=lambda: local(2028, 6, 7, 5),
                                sleep=lambda seconds: None)
    except ValueError:
        pass
    else:
        raise AssertionError("an unknown holiday year must raise")
    assert (ph.seconds_until_peak_end(("zai",), local(2028, 6, 7, 5))
            == 5 * 3600)


def test_non_utc_aware_argument():
    # 12:00 UTC+5 is 07:00 UTC - inside both windows.
    moment = dt.datetime(2027, 1, 6, 12, 0,
                         tzinfo=dt.timezone(dt.timedelta(hours=5)))
    assert ph.is_peak("zai", moment) is True
    assert ph.is_peak("deepseek", moment) is True
    flip = ph.next_change("zai", moment)
    assert flip == local(2027, 1, 6, 10)
    assert flip.tzinfo is dt.timezone.utc


def test_naive_argument_means_utc():
    assert ph.is_peak("zai", dt.datetime(2027, 1, 6, 7, 0)) is True
    assert ph.is_peak("zai", dt.datetime(2027, 1, 6, 11, 0)) is False
    assert ph.seconds_until_offpeak(
        "zai", dt.datetime(2027, 1, 6, 7, 0)) == 3 * 3600


def test_unknown_holiday_year_is_an_error():
    # 2028 holidays are not announced yet (the State Council publishes
    # them in the previous November): no silent weekends-only answer.
    try:
        ph.is_peak("deepseek", local(2028, 6, 7, 7))
    except ValueError:
        pass
    else:
        raise AssertionError("an unknown holiday year must raise")
    # A year with confirmed data works to its last days, and zai does
    # not consult holidays at all.
    assert ph.is_peak("deepseek", local(2027, 12, 31, 7)) is True
    assert ph.is_peak("zai", local(2028, 6, 7, 7)) is True


def test_status_output(capsys):
    ph.main(["status", "--provider", "both",
             "--now", "2027-01-06T07:00:00Z"])
    lines = capsys.readouterr().out.splitlines()
    assert lines == [
        "zai: PEAK; off-peak at 2027-01-06T10:00:00Z (in 10800s)",
        "deepseek: PEAK; off-peak at 2027-01-06T10:00:00Z (in 10800s)",
    ]
    ph.main(["status", "--provider", "deepseek",
             "--now", "2027-01-06T07:00:00+00:00"])
    lines = capsys.readouterr().out.splitlines()
    assert lines == [
        "deepseek: PEAK; off-peak at 2027-01-06T10:00:00Z (in 10800s)",
    ]
