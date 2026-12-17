from pathlib import Path
import struct
import tempfile
import unittest

from benchmark_encoder import Variant, distance_map, hotspot, report_budgets, report_curves, refinement_qualities, score
from train_encoder_shortlist import decisions, summarize


class BenchmarkReportTests(unittest.TestCase):
    def test_distance_map_rejects_mismatched_or_invalid_pixels(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "map.pfm"
            header = b"Pf\n2 1\n-1.0\n"
            path.write_bytes(header + struct.pack("<ff", 0.5, 2.0))
            self.assertEqual(list(distance_map(path, 2, 1)), [0.5, 2.0])
            with self.assertRaises(RuntimeError):
                distance_map(path, 1, 2)
            for payload in (b"", struct.pack("<ff", 0, float("nan"))):
                path.write_bytes(header + payload)
                with self.assertRaises(RuntimeError):
                    distance_map(path, 2, 1)

    def test_hotspot_uses_source_coordinates_and_clips_partial_block(self):
        base = [1.0] * (17 * 18)
        trial = base.copy()
        trial[16] = 5.0
        trial[33] = 3.0
        self.assertEqual(hotspot(trial, base, 17, 18),
                         {"peak_x": 16, "peak_y": 17, "baseline_at_peak": 1.0, "peak_mb_delta": 3.0})

    def test_strict_budget_and_non_monotonic_quality(self):
        image = {"width": 40, "height": 20}
        variants = [Variant("ours", "", ()), Variant("tuned", "", ())]
        candidates = [
            {"variant": name, "q": q, "bytes": size, "butteraugli": dist, "encode_median_ns": ns}
            for name, q, size, dist, ns in (
                ("ours", 30, 55, 2.5, 90), ("ours", 50, 60, 2.7, 100),
                ("ours", 90, 70, 1.1, 200), ("tuned", 45, 59, 2.2, 110),
            )
        ]
        result = {(row["selection"], row["budget_bytes"]): row for row in
                  report_budgets(candidates, image, variants, [0.5, 0.6], "butteraugli")}
        self.assertEqual(result["ours", 50]["status"], "unreachable")
        self.assertIsNone(result["ours", 50]["bytes"])
        self.assertEqual(result["ours", 60]["q"], 30)
        envelope = result["ours-envelope", 60]
        self.assertEqual((envelope["winner_variant"], envelope["bytes"], envelope["grid_encode_ns"]),
                         ("tuned", 59, 500))

    def test_perceptual_output_does_not_use_butteraugli_secondary_norm(self):
        self.assertEqual(score(b"3.25\r\n3-norm: 1.5\r\n", "butteraugli"), 3.25)
        with self.assertRaises(RuntimeError):
            score(b"nan\n", "ssimulacra2")

    def test_refinement_does_not_assume_monotonic_size_or_repeat_qualities(self):
        rows = [{"q": q, "bytes": size, "ssimulacra2": val} for q, size, val in
                [(0, 60, 30), (40, 100, 40), (70, 90, 50), (100, 160, 80)]]
        self.assertEqual(list(refinement_qualities(rows, [45, 98, 98], "ssimulacra2", 1)),
                         [1, 39, 41, 69, 71])

    def test_curves_report_common_intervals_and_no_overlap(self):
        rows = [{"variant": tag, "bytes": rate, "butteraugli": score, "encode_median_ns": 100} for tag, rate, score in
                [("ours", 100, 5), ("ours", 200, 3), ("ours", 400, 1),
                 ("half", 50, 5), ("half", 100, 3), ("half", 200, 1),
                 ("outside", 10, 10), ("outside", 20, 9)]]
        one, two = report_curves(rows, {}, [Variant(name, "", ()) for name in ("ours", "half", "outside")],
                                 ["butteraugli"])
        self.assertAlmostEqual(one["score_delta"], -2)
        self.assertAlmostEqual(one["bytes_delta_pct"], -50)
        self.assertEqual(two["status"], "no-overlap")
        self.assertIsNone(two["score_delta"])

    def test_shortlist_regret_and_high_quality_fallback(self):
        satd = [100, 100, 110, 150, 300, 400, 500, 600, 700, 800]
        costs = [7, 9, 8, 2, 9, 9, 9, 9, 9, 9]
        self.assertEqual(decisions(satd, 30, 10), [0, 1, 2])
        self.assertEqual(decisions(satd, 10, 10), list(range(10)))
        report = summarize([(30, satd, costs), (10, satd, costs)], 10)
        self.assertEqual((report["recall"], report["mean_cost_regret"], report["mean_candidates"]),
                         (0.5, 2.5, 6.5))


if __name__ == "__main__":
    unittest.main()
