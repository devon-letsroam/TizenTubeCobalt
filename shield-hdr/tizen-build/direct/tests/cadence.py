#!/usr/bin/env python3
"""Measure observed display cadence from saved SurfaceFlinger snapshots of one layer."""

import argparse
import json
from pathlib import Path


def snapshots(lines):
    """Yield (refresh period, rows) for JSONL polls or plain --latency dumps."""
    period = None
    rows = []
    for raw in lines:
        line = raw.strip()
        if not line:
            continue
        if line.startswith("["):
            if period is not None:
                raise ValueError("unexpected JSON inside a latency dump")
            poll = json.loads(line)
            if not isinstance(poll, list) or len(poll) != 2 or not isinstance(poll[1], list):
                raise ValueError("expected [poll time, latency rows]")
            yield None, poll[1]
            continue
        fields = line.split()
        if len(fields) == 1:
            if period is not None:
                yield period, rows
            period, rows = int(line), []
            if period <= 0:
                raise ValueError("invalid refresh period")
        elif period is not None and len(fields) == 3:
            rows.append(list(map(int, fields)))
        else:
            raise ValueError("expected a refresh period followed by three timestamps per row")
    if period is not None:
        yield period, rows


def report(polls, *, start_ns=0, end_ns=2**62, pq_clear=False, refresh_ns=None):
    if start_ns >= end_ns:
        raise ValueError("start must precede end")
    presentations, links, periods = set(), set(), set()
    for period, rows in polls:
        if period is not None:
            periods.add(period)
        previous = None
        for row in rows:
            if not isinstance(row, list) or len(row) != 3 or any(type(x) is not int for x in row):
                raise ValueError("expected three integer timestamps per latency row")
            _, actual, ready = row
            # Zeroes are unused slots. Unresolved fences have sentinel timestamps.
            if not (0 < actual < 2**62 and 0 < ready < 2**62):
                previous = None
                continue
            presentations.add(actual)
            if previous is not None and previous < actual:
                links.add((previous, actual))
            previous = actual

    if refresh_ns is None:
        if len(periods) > 1:
            raise ValueError("refresh periods differ across dumps")
        refresh_ns = next(iter(periods), 16_683_333)
    if refresh_ns <= 0:
        raise ValueError("refresh period must be positive")
    times = sorted(t for t in presentations if start_ns <= t < end_ns)
    clear = times.pop(0) if pq_clear and times else None
    if not times:
        raise ValueError("no video presentations in the selected window")

    # A ring can turn over between polls. A pair only proves a real interval
    # if at least one snapshot actually contained both as adjacent rows.
    observed, gaps = [], []
    for a, b in zip(times, times[1:]):
        if (a, b) in links:
            observed.append((b - a, a))
        else:
            gaps.append([a, b])
    durations = sorted(dt for dt, _ in observed)
    count = len(observed)
    missed = [max(0, (dt + refresh_ns // 2) // refresh_ns - 1) for dt in durations]
    longest, at = max(observed, key=lambda pair: pair[0], default=(None, None))
    return {
        "refresh_ns": refresh_ns,
        "pq_clear_ns": clear,
        "first_ns": times[0],
        "last_ns": times[-1],
        "presentations": len(times),
        "intervals": count,
        "coverage_gaps": len(gaps),
        "coverage_gaps_ns": gaps,
        "fps": round(count * 1e9 / sum(durations), 3) if count else None,
        "long_intervals": sum(n > 0 for n in missed),
        "estimated_missed_refreshes": sum(missed),
        "p99_ms": durations[(99 * count - 1) // 100] / 1e6 if count else None,
        "longest_ms": longest / 1e6 if count else None,
        "longest_start_ns": at,
        "longest_at_s": (at - times[0]) / 1e9 if count else None,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path, help="samples.jsonl or saved --latency dumps")
    parser.add_argument("--start-ns", type=int, default=0, help="first allowed presentation time, inclusive")
    parser.add_argument("--end-ns", type=int, default=2**62, help="stop before this presentation time")
    parser.add_argument("--pq-clear", action="store_true",
                        help="exclude the first presentation in the window as a known black PQ buffer")
    parser.add_argument("--refresh-ns", type=int, help="override the dump period or JSONL default of 16683333 ns")
    args = parser.parse_args()

    def polls():
        for path in args.files:
            with path.open(encoding="utf-8") as stream:
                yield from snapshots(stream)

    try:
        result = report(polls(), start_ns=args.start_ns, end_ns=args.end_ns,
                        pq_clear=args.pq_clear, refresh_ns=args.refresh_ns)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
