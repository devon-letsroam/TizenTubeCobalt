#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Summarize one TR_TRACE offscreen run, charging hidden pictures to the next visible picture."""
import argparse
import math
import re
import statistics
import sys

LINE = re.compile(r"coded (\d+)( hidden)? parse ([\d.]+) submit ([\d.]+) reuse ([\d.]+)"
                  r" inter ([\d.]+) intra ([\d.]+) filter ([\d.]+) RGB ([\d.]+) read ([\d.]+)")
TOTAL = re.compile(r"(\d+) visible frames, ([\d.]+) fps overall, (.*)")
COLUMNS = ("parse", "submit", "wait", "motion", "intra", "filter", "RGB", "read")


def frames(lines):
    coded = {}
    total = None
    for line in lines:
        if "timing includes verification" in line:
            raise ValueError("omit --crc and --dump for timing")
        entry = LINE.fullmatch(line.strip())
        if entry:
            index, hidden, *values = entry.groups()
            index = int(index)
            if index in coded:
                raise ValueError("more than one trace supplied")
            coded[index] = (bool(hidden), tuple(map(float, values)))
        match = TOTAL.fullmatch(line.strip())
        if match:
            total = match
    if not coded or not total or sorted(coded) != list(range(1, len(coded) + 1)):
        raise ValueError("missing trace data or incomplete run")
    visible, costs = [], [0.0] * len(COLUMNS)
    for index in sorted(coded):
        hidden, data = coded[index]
        costs = [a + b for a, b in zip(costs, data)]
        if not hidden:
            visible.append(dict(zip(COLUMNS, costs)))
            costs = [0.0] * len(COLUMNS)
    if coded[len(coded)][0] or len(visible) != int(total[1]):
        raise ValueError("coded and visible counts disagree")
    return visible, total[0]


def summarize(rows):
    # The CPU parses the next picture during GPU reconstruction. Reporting
    # these times separately avoids adding overlapped work to the frame time.
    for row in rows:
        row["CPU"] = row["parse"] + row["submit"]
        row["GPU"] = row["motion"] + row["intra"] + row["filter"] + row["RGB"]
    print("ms/visible   mean    p50    p90    p99    max    >16.68   >12.50")
    for key in (*COLUMNS[:-1], "CPU", "GPU"):
        numbers = sorted(row[key] for row in rows)
        values = [statistics.mean(numbers)] + [
            numbers[math.ceil(p * len(numbers)) - 1] for p in (0.5, 0.9, 0.99, 1)]
        over = [100 * sum(t > budget for t in numbers) / len(numbers)
                for budget in (1000 / 59.94, 12.5)]
        print(f"{key:10}" + "".join(f"{n:7.2f}" for n in values)
              + "".join(f"{n:8.1f}%" for n in over))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("trace", nargs="?", type=argparse.FileType("r"), default=sys.stdin)
    p.add_argument("--warmup", type=int, default=10, help="initial visible frames to exclude")
    args = p.parse_args()
    try:
        data, total = frames(args.trace)
    except ValueError as exc:
        p.error(str(exc))
    if not 0 <= args.warmup < len(data):
        p.error("warmup must leave at least one sample")
    print(total)
    print(f"Stage times across {len(data)-args.warmup} frames after {args.warmup} warmup.")
    summarize(data[args.warmup:])
    print("The CPU and GPU overlap. Time over budget is not a displayed drop count.")


if __name__ == "__main__":
    main()
