import unittest

from benchmark_encoder import Variant, report_budgets, score


class BenchmarkReportTests(unittest.TestCase):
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


if __name__ == "__main__":
    unittest.main()
