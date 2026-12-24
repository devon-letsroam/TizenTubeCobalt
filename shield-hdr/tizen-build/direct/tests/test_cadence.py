"""Synthetic checks for the offline SurfaceFlinger cadence report."""

import json
import unittest

from cadence import report, snapshots


def poll(*times):
    return json.dumps([0.25, [[0, t, t - 1] for t in times]])


class CadenceTest(unittest.TestCase):
    def test_overlapping_snapshots_count_actual_presentations_once(self):
        lines = [poll(10, 20, 20, 30), poll(20, 30, 60), poll(10, 20)]
        result = report(snapshots(lines), refresh_ns=10)
        self.assertEqual(result["presentations"], 4)
        self.assertEqual(result["intervals"], 3)
        self.assertEqual(result["coverage_gaps"], 0)
        self.assertEqual(result["long_intervals"], 1)
        self.assertEqual(result["estimated_missed_refreshes"], 2)
        self.assertEqual(result["longest_start_ns"], 30)

    def test_missing_overlap_is_unknown_even_if_timestamps_are_close(self):
        lines = [poll(10, 20), poll(30, 40), poll(1000, 1010)]
        result = report(snapshots(lines), refresh_ns=10)
        self.assertEqual(result["coverage_gaps_ns"], [[20, 30], [40, 1000]])
        self.assertEqual(result["intervals"], 3)
        self.assertEqual(result["estimated_missed_refreshes"], 0)
        self.assertEqual(result["fps"], 100_000_000)
        # An overlapping snapshot can supply previously missing evidence.
        result = report(snapshots(lines + [poll(20, 30)]), refresh_ns=10)
        self.assertEqual(result["coverage_gaps_ns"], [[40, 1000]])

    def test_plain_dumps_respect_header_and_ignore_unresolved_fences(self):
        lines = ["20000000", "0 0 0", "2 20000000 15", "2 40000000 35",
                 "2 9223372036854775807 45", "2 60000000 0", "2 80000000 75",
                 "20000000", "0 80000000 75", "0 120000000 95"]
        result = report(snapshots(lines))
        self.assertEqual(result["refresh_ns"], 20_000_000)
        self.assertEqual(result["intervals"], 2)
        self.assertEqual(result["coverage_gaps_ns"], [[40_000_000, 80_000_000]])
        self.assertEqual(result["estimated_missed_refreshes"], 1)
        self.assertEqual(result["longest_ms"], 40)
        self.assertEqual(result["longest_at_s"], 0.06)
        self.assertEqual(result["fps"], 33.333)

    def test_clear_and_trims_are_explicit(self):
        lines = [poll(10, 20, 120, 130, 140, 250)]
        raw = report(snapshots(lines), start_ns=20, end_ns=250, refresh_ns=10)
        self.assertEqual(raw["estimated_missed_refreshes"], 9)
        trimmed = report(snapshots(lines), start_ns=20, end_ns=250, pq_clear=True, refresh_ns=10)
        self.assertEqual(trimmed["pq_clear_ns"], 20)
        self.assertEqual(trimmed["first_ns"], 120)
        self.assertEqual(trimmed["last_ns"], 140)
        self.assertEqual(trimmed["intervals"], 2)
        self.assertEqual(trimmed["estimated_missed_refreshes"], 0)

    def test_nearest_rank_percentile_and_real_long_gap(self):
        lines = [poll(*range(10_000_000, 1_000_000_001, 10_000_000), 1_600_000_000)]
        result = report(snapshots(lines), refresh_ns=10_000_000)
        self.assertEqual(result["p99_ms"], 10)
        self.assertEqual(result["longest_ms"], 600)
        self.assertEqual(result["estimated_missed_refreshes"], 59)

    def test_no_intervals_and_invalid_inputs(self):
        result = report(snapshots([poll(20), poll(40)]))
        self.assertIsNone(result["fps"])
        self.assertIsNone(result["p99_ms"])
        self.assertIsNone(result["longest_start_ns"])
        self.assertEqual(result["coverage_gaps"], 1)
        for data in ([], ["500", "600", "0 20 10"], ["[0, [[1, 2]]]"], ["100", "0 1"]):
            with self.assertRaises(ValueError):
                report(snapshots(data))


if __name__ == "__main__":
    unittest.main()
