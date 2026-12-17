from pathlib import Path
from importlib.util import find_spec
import struct
import tempfile
import unittest

from benchmark_encoder import (Variant, budget_winners, butteraugli_scores, distance_map, hotspot, regions,
                              report_budgets, report_curves, refinement_qualities, score)
from review_encoder import compare, scene_intervals
from train_encoder_shortlist import decisions, summarize


class BenchmarkReportTests(unittest.TestCase):
    def test_secondary_distance_is_optional_and_minimized(self):
        self.assertEqual(butteraugli_scores(b"2.5\n"), {"butteraugli": 2.5})
        both = butteraugli_scores(b"3.25\r\n3-norm: 1.5\r\n")
        self.assertEqual(both, {"butteraugli": 3.25, "butteraugli_3norm": 1.5})
        with self.assertRaises(RuntimeError):
            butteraugli_scores(b"3.25\n3-norm: nan\n")
        rows = [dict(both, q=10, bytes=100), dict(both, q=20, bytes=110, butteraugli_3norm=1.4)]
        self.assertEqual(budget_winners(rows, 110, "butteraugli_3norm")["q"], 20)

    @unittest.skipUnless(find_spec("numpy"), "regional diagnostics require numpy")
    def test_region_straddles_boundaries_and_clips_small_images(self):
        pixels = [float(4 <= x < 12 and 3 <= y < 11) for y in range(12) for x in range(16)]
        result = regions(pixels, 16, 12, [0] * len(pixels))
        self.assertEqual(result["butteraugli_worst8"], 1)
        self.assertAlmostEqual(result["butteraugli_worst32"], 1 / 3)
        self.assertAlmostEqual(result["worse_area_pct"], 100 / 3)
        result = regions(list(range(1000)), 40, 25)
        self.assertEqual((result["butteraugli_p99"], result["butteraugli_p999"]), (989, 998))

    def test_bootstrap_counts_originals_not_resizes(self):
        groups = {"a": [1, 3, 5], "b": [-1]}
        result = scene_intervals(groups)
        self.assertEqual((result["scenes"], result["mean"]), (2, 1))
        self.assertEqual(result, scene_intervals({"b": [-1], "a": [3]}))
        self.assertEqual((result["ci_low"], result["ci_high"]), (-1, 3))

    def test_screen_separates_peak_flags_from_regions_and_size_misses(self):
        metrics = ["ssimulacra2", "butteraugli", "butteraugli_3norm", "butteraugli_worst16"]

        def screen(peak=0, regional=0, gap=0):
            def rows(scene, variant):
                return [dict(scene=scene, scene_group=scene, input_sha256=scene, edge=896, phase="grid", q=q,
                             webp_sha256=variant, bytes=q * 10 + gap * variant, ssimulacra2=q + 2 * variant,
                             butteraugli=5 - q / 10 + peak * variant, butteraugli_3norm=4 - q / 10 - variant,
                             butteraugli_worst16=5 - q / 10 + regional * variant) for q in (10, 20)]
            inputs = {i: {"ours": rows(i, 0), "trial": rows(i, 1)} for i in range(6)}
            return compare(inputs, "ours", "trial", metrics)[0]

        self.assertEqual(screen()["status"], "candidate")
        self.assertEqual(screen(peak=.4)["status"], "peak-review")
        self.assertEqual(screen(regional=.4)["status"], "regional-review")
        self.assertEqual(screen(gap=3)["status"], "insufficient-coverage")
        self.assertEqual(screen(gap=1)["matched"], 12)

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
