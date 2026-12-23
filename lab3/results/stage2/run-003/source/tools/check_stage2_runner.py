#!/usr/bin/env python3
"""проверки разбора результатов, расчёта нагрузки и классификации повторов"""

from pathlib import Path
import sys
import tempfile
import unittest

CPP = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CPP))
from bench_stage2 import Series, expected_counts, observer_summary, parse_result


class RunnerChecks(unittest.TestCase):
    def test_integer_period(self):
        self.assertEqual(expected_counts(25, 5, 20), (625, 500))
        self.assertEqual(expected_counts(35, 5, 20), (876, 700))
        self.assertEqual(expected_counts(25, 0.5, 2), (63, 50))

    def test_parse(self):
        line = "25 500 225.6 290.2 290.5 0.00 21.20 99.23 0 0 0 37.4 12 242 HOLDS"
        self.assertEqual(parse_result(line)["answered_pct"], 99.23)
        with self.assertRaises(ValueError):
            parse_result(line + "\n" + line)
        with self.assertRaises(ValueError):
            parse_result(line.replace("290.2", "nan"))

    def test_occupancy_integral(self):
        samples = [{"t": i / 20, "requests": max(0, 5 * i - 5), "inFlightNow": 10}
                   for i in range(101)]
        result = observer_summary(samples, 1, 3, 0.05)
        self.assertAlmostEqual(result["mean_in_flight"], 10)
        self.assertAlmostEqual(result["price_rate"], 100)
        self.assertAlmostEqual(result["mean_remote_ms"], 100)
        with self.assertRaises(ValueError):
            observer_summary([{"t": 0, "requests": 0}], 1, 3, 0.05)

    def test_one_failed_repeat_is_not_hidden_by_median(self):
        samples = []
        for repeat, answered in enumerate((99.1, 99.2, 97.9), 1):
            metrics = parse_result(f"25 500 225 290 291 0 20 {answered} 0 0 0 37 12 240 "
                                   + ("HOLDS" if answered >= 98 else "fails"))
            samples.append({"label": "coro", "pool": 0, "rate": 25, "repeat": repeat,
                            "metrics": metrics, "observation": {"mean_in_flight": 80, "price_rate": 1000,
                            "mean_remote_ms": 80, "observed_peak_in_flight": 100, "cpu_cores_average": 0.1},
                            "failure_reasons": [] if answered >= 98 else ["answered < 98%"]})
        (CPP / "out").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=CPP / "out", prefix="stage2-runner-check-") as temporary:
            series = object.__new__(Series)
            series.root = Path(temporary)
            series.manifest = {"parameters": {"repeats": 3}}
            series.collected = lambda: samples
            row, = series.tables()
            self.assertGreater(row["answered_pct"], 98)
            self.assertEqual(row["holds_runs"], 2)
            self.assertEqual(row["result"], "fails")


if __name__ == "__main__":
    unittest.main()
