#!/usr/bin/env python3
"""Peak/off-peak hours of the swarm's LLM providers, and the sleep timer
of the coordinator (skills/profiles/coordinator/SKILL.md,
`@anchor:coordinator-profile-peak-hours`).

Only the provider-documented schedules are encoded (2027-01-02; sources:
https://docs.z.ai/devpack/overview,
https://docs.z.ai/devpack/notice/usage-revision,
https://api-docs.deepseek.com/quick_start/pricing):

- ``zai`` (Z.ai GLM Coding Plan): peak Mon-Fri 06:00-10:00 UTC; the
  weekend is off-peak all day; the docs do not mention Chinese holidays -
  none are taken into account.
- ``deepseek`` (DeepSeek API): peak Mon-Fri 01:00-04:00 and 06:00-10:00
  UTC; off-peak is everything else, "including weekends and Chinese
  public holidays" in full. The holiday dates are announced yearly by the
  State Council of the PRC (published the previous November); only the
  confirmed years carry data - an unknown year raises, it never answers
  as if there were no holidays.

The make-up weekend workdays are not encoded anywhere: they fall on
Saturday/Sunday, which is off-peak for DeepSeek regardless, so they
change nothing. (2027: 2027-01-31 and 2027-02-14 are confirmed by the
Xinhua retelling of the official notice; 2027-05-08, 2027-09-26,
2027-10-09 are known from the secondary source
https://studycli.org/chinese-holidays/2027 - irrelevant either way.)

A peak window's UTC date and Beijing (UTC+8) date coincide (01:00-10:00
UTC is 09:00-18:00 of the same Beijing day), so the weekday and holiday
checks may take the UTC date.

Membership is decided by the minute of day: the state changes only at
whole hours (00:00, 01:00, 04:00, 06:00, 10:00 UTC), the seconds of a
boundary minute stay with the minute's state. A naive datetime argument
means UTC; an aware one is converted.

CLI::

    peak_hours.py status [--provider zai|deepseek|both] [--now ISO8601]
    peak_hours.py sleep-until-offpeak [--provider zai|deepseek|both] [--chunk SECONDS]
    peak_hours.py sleep-until-peak-end [--provider zai|deepseek|both] [--chunk SECONDS]

``status`` prints the state and the next change in UTC. ``sleep-until-offpeak``
is the in-peak timer: it sleeps in chunks (``--chunk``, 60 s by default) until
every requested provider is off-peak, then exits 0; when a provider is already
off-peak its wait is 0, so it returns at once - use it only when the peak
window is running. ``sleep-until-peak-end`` is the pre-peak timer: it waits
until the end of the nearest continuous interval in which at least one
requested provider is in peak - the union of their schedules (the providers'
holidays differ, so waiting out every provider's own upcoming window would
sit out the whole gap between them) - then exits 0. Both timers are run by
the coordinator through Bash in the background, and the session wakes when
the command completes. Near a year whose holiday dates are not confirmed yet
the deepseek answers raise instead of guessing; feed the tool the confirmed
dates when the State Council publishes them.
"""

from __future__ import annotations

import argparse
import datetime as _dt
import math
import sys
import time

UTC = _dt.timezone.utc

PROVIDERS = ("zai", "deepseek")

# The peak windows as (start_minute, end_minute) of the UTC day, the end
# exclusive. Z.ai: 06:00-10:00. DeepSeek: 01:00-04:00 and 06:00-10:00.
PEAK_WINDOWS = {
    "zai": ((360, 600),),
    "deepseek": ((60, 240), (360, 600)),
}

# The whole hours a state change can happen at (window edges and the day
# boundary of the weekend/holiday regime).
_BOUNDARY_HOURS = (0, 1, 4, 6, 10)

# `next_change` scans forward day by day; the longest off-peak stretch the
# known data can produce is the National Day gap (Thu 2027-09-30 10:00 UTC
# -> Fri 2027-10-08 01:00 UTC, ~7.6 days), 15 days covers it with a margin.
_SCAN_DAYS = 15

# Chinese public holidays (the days off), by year - the full official
# ranges as (month, day, until_month, until_day), weekend days included
# (a weekend day is off-peak anyway). 2026: the notice of 2025-11-04,
# http://www.gov.cn/gongbao/2025/issue_12406/202511/content_7048922.html.
# 2027: the notice published 2026-11-05 - the Xinhua retelling
# https://www.news.cn/20261105/ac6792e1565949dc8e7d6e8261b9a055/c.html and
# https://english.www.gov.cn/policies/latestreleases/202611/06/content_WS6aed74dcc6d00ca5f9a0e22e.html;
# the 2027 make-up workdays 2027-05-08/2027-09-26/2027-10-09 are known
# only from the secondary source
# https://studycli.org/chinese-holidays/2027 and do not affect the peak
# either way (weekends are off-peak).
_CN_HOLIDAY_RANGES = {
    2026: ((1, 1, 1, 3), (2, 15, 2, 23), (4, 4, 4, 6), (5, 1, 5, 5),
           (6, 19, 6, 21), (9, 25, 9, 27), (10, 1, 10, 7)),
    2027: ((1, 1, 1, 3), (2, 5, 2, 13), (4, 3, 4, 5), (5, 1, 5, 5),
           (6, 9, 6, 9), (9, 15, 9, 15), (10, 1, 10, 7)),
}


def _expand_holidays(year, ranges):
    days = set()
    for month, day, until_month, until_day in ranges:
        cursor = _dt.date(year, month, day)
        until = _dt.date(year, until_month, until_day)
        while cursor <= until:
            days.add(cursor)
            cursor += _dt.timedelta(days=1)
    return frozenset(days)


_CN_HOLIDAYS = {year: _expand_holidays(year, ranges)
                for year, ranges in _CN_HOLIDAY_RANGES.items()}


def _now_utc():
    return _dt.datetime.now(UTC)


def _normalize_provider(provider):
    if provider not in PROVIDERS:
        raise ValueError(
            f"unknown provider {provider!r}; expected one of {PROVIDERS}")
    return provider


def _as_utc(moment):
    if moment.tzinfo is None:
        return moment.replace(tzinfo=UTC)
    return moment.astimezone(UTC)


def _holidays(provider, year):
    if provider != "deepseek":
        return frozenset()  # Z.ai docs mention no holidays - none taken into account.
    try:
        return _CN_HOLIDAYS[year]
    except KeyError:
        raise ValueError(
            f"deepseek: the Chinese public holidays of {year} are not known "
            "here (the State Council announces them in the previous "
            "November) - add the confirmed dates to skynet/tools/peak_hours.py "
            "instead of answering without them") from None


def is_peak(provider, moment):
    """Whether ``moment`` (naive means UTC) falls into the provider's
    peak time: a weekday by the UTC date, outside the Chinese public
    holidays (DeepSeek), inside the peak windows (minute of day)."""
    provider = _normalize_provider(provider)
    moment = _as_utc(moment)
    if moment.weekday() >= 5:  # Saturday, Sunday
        return False
    if moment.date() in _holidays(provider, moment.year):
        return False
    minute_of_day = moment.hour * 60 + moment.minute
    return any(start <= minute_of_day < end
               for start, end in PEAK_WINDOWS[provider])


def next_change(provider, moment):
    """The next UTC moment, strictly after ``moment``, when the
    provider's peak state flips; the states change only at whole hours
    (00:00, 01:00, 04:00, 06:00, 10:00 UTC), so those are the
    candidates."""
    provider = _normalize_provider(provider)
    moment = _as_utc(moment)
    state = is_peak(provider, moment)
    day = moment.date()
    for _ in range(_SCAN_DAYS):
        for hour in _BOUNDARY_HOURS:
            candidate = _dt.datetime.combine(day, _dt.time(hour), tzinfo=UTC)
            if candidate <= moment:
                continue
            if is_peak(provider, candidate) != state:
                return candidate
        day += _dt.timedelta(days=1)
    raise RuntimeError(
        f"{provider}: no peak-state change within {_SCAN_DAYS} days of "
        f"{moment.isoformat()}; the schedule data is stale")


def seconds_until_offpeak(provider, moment):
    """Whole seconds until the provider leaves the peak; 0 when already
    off-peak. Rounded up - the timer wakes not earlier than the flip."""
    moment = _as_utc(moment)
    if not is_peak(provider, moment):
        return 0
    until = next_change(provider, moment)
    return math.ceil((until - moment).total_seconds())


def _union_peak_end(providers, moment):
    """The end of the nearest continuous interval in which at least one of
    ``providers`` is in peak - the union of their peak schedules.

    When ``moment`` is inside such an interval the walk starts there,
    otherwise at the nearest peak opening among the providers (each
    off-peak ``next_change`` is exactly that). While any provider is in
    peak at the cursor, the cursor jumps past the latest flip of the
    providers in peak - a provider opening mid-interval extends it - and
    the interval ends at the first moment where none of them is in peak."""
    providers = tuple(_normalize_provider(name) for name in providers)
    moment = _as_utc(moment)
    if not any(is_peak(name, moment) for name in providers):
        moment = min(next_change(name, moment) for name in providers)
    while True:
        active = [name for name in providers if is_peak(name, moment)]
        if not active:
            return moment
        moment = max(next_change(name, moment) for name in active)


def seconds_until_peak_end(providers, moment):
    """Whole seconds until the end of the nearest continuous interval in
    which at least one provider of ``providers`` is in peak. Rounded up -
    the timer wakes not earlier than the interval end."""
    moment = _as_utc(moment)
    end = _union_peak_end(providers, moment)
    return math.ceil((end - moment).total_seconds())


def sleep_until_offpeak(providers, chunk_seconds=60, now_fn=_now_utc,
                        sleep=time.sleep):
    """Sleep in chunks of at most ``chunk_seconds`` until every provider
    of ``providers`` is off-peak; return the total seconds slept. The
    state is re-checked after every chunk, and a chunk never runs past
    the flip (``now_fn``/``sleep`` are overridable for the tests)."""
    providers = tuple(_normalize_provider(name) for name in providers)
    slept = 0
    while True:
        moment = _as_utc(now_fn())
        pending = [seconds_until_offpeak(name, moment) for name in providers]
        pending = [seconds for seconds in pending if seconds > 0]
        if not pending:
            return slept
        chunk = min(chunk_seconds, max(pending))
        sleep(chunk)
        slept += chunk


def sleep_until_peak_end(providers, chunk_seconds=60, now_fn=_now_utc,
                         sleep=time.sleep):
    """Sleep in chunks of at most ``chunk_seconds`` until the end of the
    nearest continuous interval in which at least one provider of
    ``providers`` is in peak; return the total seconds slept. The deadline
    is fixed when the timer starts - the union interval is computed once
    (``now_fn``/``sleep`` are overridable for the tests)."""
    providers = tuple(_normalize_provider(name) for name in providers)
    start = _as_utc(now_fn())
    deadline = _union_peak_end(providers, start)
    slept = 0
    while True:
        moment = _as_utc(now_fn())
        remaining = (deadline - moment).total_seconds()
        if remaining <= 0:
            return slept
        chunk = min(chunk_seconds, math.ceil(remaining))
        sleep(chunk)
        slept += chunk


def _scope(choice):
    return PROVIDERS if choice == "both" else (choice,)


def _fmt(moment):
    return moment.strftime("%Y-%m-%dT%H:%M:%SZ")


def _parse_moment(text):
    text = text.strip()
    if text.endswith(("Z", "z")):
        text = text[:-1] + "+00:00"
    return _as_utc(_dt.datetime.fromisoformat(text))


def cmd_status(args):
    moment = _parse_moment(args.now) if args.now else _now_utc()
    for provider in _scope(args.provider):
        peak = is_peak(provider, moment)
        flip = next_change(provider, moment)
        state, target = ("PEAK", "off-peak") if peak else ("OFF-PEAK", "peak")
        wait = math.ceil((flip - moment).total_seconds())
        print(f"{provider}: {state}; {target} at {_fmt(flip)} (in {wait}s)")


def cmd_sleep(args):
    slept = sleep_until_offpeak(_scope(args.provider), chunk_seconds=args.chunk)
    print(f"all requested providers are off-peak (slept {slept}s)")


def cmd_sleep_peak_end(args):
    slept = sleep_until_peak_end(_scope(args.provider),
                                 chunk_seconds=args.chunk)
    print("the nearest peak interval of the requested providers has ended "
          f"(slept {slept}s)")


def main(argv=None):
    parser = argparse.ArgumentParser(
        prog="peak_hours.py",
        description="Peak/off-peak hours of the swarm's LLM providers and "
                    "the coordinator's sleep timer (skills/profiles/"
                    "coordinator/SKILL.md).")
    sub = parser.add_subparsers(dest="command", required=True)

    status = sub.add_parser(
        "status", help="print the peak state and the next change (UTC)")
    status.add_argument("--provider", choices=("zai", "deepseek", "both"),
                        default="both",
                        help="which providers to report (default: both)")
    status.add_argument("--now", metavar="ISO8601",
                        help="the moment to report for (default: now; "
                             "naive means UTC)")
    status.set_defaults(handler=cmd_status)

    sleeper = sub.add_parser(
        "sleep-until-offpeak",
        help="in-peak timer: sleep in chunks until every requested provider "
             "is off-peak, then exit 0 (returns at once when already "
             "off-peak)")
    sleeper.add_argument("--provider", choices=("zai", "deepseek", "both"),
                         default="both")
    sleeper.add_argument("--chunk", type=int, default=60, metavar="SECONDS",
                         help="the largest single sleep (default: 60)")
    sleeper.set_defaults(handler=cmd_sleep)

    prepeak = sub.add_parser(
        "sleep-until-peak-end",
        help="pre-peak timer: sleep in chunks until the end of the nearest "
             "continuous interval with at least one requested provider in "
             "peak, then exit 0")
    prepeak.add_argument("--provider", choices=("zai", "deepseek", "both"),
                         default="both")
    prepeak.add_argument("--chunk", type=int, default=60, metavar="SECONDS",
                         help="the largest single sleep (default: 60)")
    prepeak.set_defaults(handler=cmd_sleep_peak_end)

    args = parser.parse_args(argv)
    if args.command in ("sleep-until-offpeak", "sleep-until-peak-end") \
            and args.chunk < 1:
        parser.error("--chunk must be >= 1")
    return args.handler(args)


if __name__ == "__main__":
    sys.exit(main())
