"""Synthetic-trace checks for stage1.py's grading. No hardware.

    python3 -m unittest discover -s prototyping/stage1-adc
"""

import argparse
import contextlib
import csv
import io
import os
import random
import re
import sys
import tempfile
import types
import unittest
from collections import deque

try:
    import serial  # noqa: F401
except ImportError:
    stub = types.ModuleType("serial")
    stub.tools = types.ModuleType("serial.tools")
    stub.tools.list_ports = types.ModuleType("serial.tools.list_ports")
    sys.modules.update({"serial": stub, "serial.tools": stub.tools,
                        "serial.tools.list_ports": stub.tools.list_ports})

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stage1  # noqa: E402


class FakeBoard(stage1.Board):
    """Replays one stream capture as the app's serial lines."""

    def __init__(self, raw, drop=(), late=0):
        self.port = "fake"
        self.lines = deque([f"STREAM_START,channel=ain0,rate_hz=1000,n={len(raw)}"])
        self.lines += [f"S,{i},{v}" for i, v in enumerate(raw) if i not in drop]
        self.lines.append(f"STREAM_END,n={len(raw)},late={late}")

    def send(self, line):
        pass

    def read_line(self, timeout):
        return self.lines.popleft()


def flat(value, ms):
    return [value] * ms


def ramp(a, b, ms):
    return [a + (b - a) * i / ms for i in range(ms)]


def noisy(trace, seed=1):
    rng = random.Random(seed)
    return [round(v + rng.gauss(0, 2)) for v in trace]


def presses(depths, rest=1000, hold=500):
    trace = flat(rest, 1000)
    for d in depths:
        trace += ramp(rest, rest + d, 50) + flat(rest + d, hold) + ramp(rest + d, rest, 50)
        trace += flat(rest, 500)
    return trace


def taps(count, rest=1000, depth=700):
    trace = flat(rest, 1000)
    for _ in range(count):
        trace += ramp(rest, rest + depth, 10) + flat(rest + depth, 20)
        trace += ramp(rest + depth, rest, 10) + flat(rest, 60)
    return trace + flat(rest, 500)


class Capture:
    def __init__(self, measure, raw, **board):
        with tempfile.TemporaryDirectory() as out:
            args = argparse.Namespace(yes=True, seconds=None, out=out, rounds=5)
            with contextlib.redirect_stdout(io.StringIO()):
                rows = measure(FakeBoard(raw, **board), {}, args)
            (name,) = os.listdir(out)
            with open(os.path.join(out, name)) as f:
                self.settings = f.readline()
                self.csv = list(csv.reader(f))
        self.rows = {r.metric: r for r in rows}

    def result(self, metric):
        return self.rows[metric].result

    def measured(self, metric):
        return self.rows[metric].measured


def stroke(*legs, rest=1000):
    """Rest for one second, then ramp through each (level, ms) leg in turn."""
    trace, level = flat(rest, 1000), rest
    for target, ms in legs:
        trace += ramp(level, target, ms) if ms else []
        level = target
    return trace


class Curve(unittest.TestCase):
    def bottom(self, c):
        return int(c.measured("Bottom-out ADC value").split()[0])

    def test_overshoot_then_held_endpoint_reports_the_hold_and_fails(self):
        trace = stroke((1600, 1000), (1350, 300)) + flat(1350, 1000)
        c = Capture(stage1.measure_curve, noisy(trace))
        self.assertLessEqual(abs(self.bottom(c) - 1350), 5)
        self.assertEqual(c.result("Linearity"), "FAIL")
        self.assertNotEqual(c.result("Usable ADC range"), "PASS")

    def test_small_overshoot_into_the_held_endpoint_fails(self):
        trace = stroke((1615, 1000), (1600, 100)) + flat(1600, 1000)
        c = Capture(stage1.measure_curve, noisy(trace))
        self.assertEqual(c.result("Linearity"), "FAIL")
        top_at = int(re.search(r"from (\d+) ms", c.measured("Linearity")).group(1))
        self.assertLessEqual(abs(top_at - 2000), 20)

    def test_short_held_stroke_fails_range(self):
        c = Capture(stage1.measure_curve, noisy(stroke((1040, 500)) + flat(1040, 1000)))
        self.assertEqual(c.result("Usable ADC range"), "FAIL")

    def test_range_comes_from_the_final_hold_not_an_earlier_shelf(self):
        trace = stroke((1490, 1000)) + flat(1490, 600) + ramp(1490, 1505, 50) + flat(1505, 1000)
        c = Capture(stage1.measure_curve, noisy(trace))
        self.assertLessEqual(abs(self.bottom(c) - 1505), 5)
        self.assertEqual(c.result("Usable ADC range"), "PASS")

    def test_one_count_step_at_rest_is_not_a_reversal(self):
        trace = flat(1001, 250) + flat(1000, 750) + ramp(1000, 1600, 1000) + flat(1600, 1000)
        c = Capture(stage1.measure_curve, [round(v) for v in trace])
        self.assertEqual(c.result("Linearity"), "check plot")

    def test_two_count_drift_at_rest_is_not_a_reversal(self):
        trace = flat(1002, 300) + flat(1001, 300) + flat(1000, 400) + ramp(1000, 1600, 1000)
        c = Capture(stage1.measure_curve, [round(v) for v in trace + flat(1600, 1000)])
        self.assertEqual(c.result("Linearity"), "check plot")

    def test_clean_stroke_grades_range_and_leaves_dead_zones_to_the_plot(self):
        trace = stroke((1200, 1500), rest=2000) + flat(1200, 1000)
        c = Capture(stage1.measure_curve, noisy(trace))
        self.assertLessEqual(abs(self.bottom(c) - 1200), 5)
        self.assertEqual(c.result("Usable ADC range"), "PASS")
        self.assertEqual(c.result("Linearity"), "check plot")

    def test_release_before_the_end_is_not_graded(self):
        trace = stroke((1600, 1500), (1000, 1500)) + flat(1000, 500)
        c = Capture(stage1.measure_curve, noisy(trace))
        self.assertEqual(c.result("Usable ADC range"), "inconclusive")
        self.assertEqual(c.result("Linearity"), "inconclusive")

    def test_still_moving_at_the_end_is_not_graded(self):
        c = Capture(stage1.measure_curve, noisy(stroke((1600, 9000))))
        self.assertEqual(c.result("Usable ADC range"), "inconclusive")
        self.assertIn("not settled at bottom-out", c.measured("Linearity"))

    def test_pressing_during_the_rest_window_is_not_graded(self):
        trace = flat(1000, 200) + ramp(1000, 1600, 2000) + flat(1600, 1000)
        c = Capture(stage1.measure_curve, noisy(trace))
        self.assertEqual(c.result("Linearity"), "inconclusive")
        self.assertIn("not settled at rest", c.measured("Usable ADC range"))


class Repeat(unittest.TestCase):
    def test_shallow_press_below_detection_makes_the_run_inconclusive(self):
        c = Capture(stage1.measure_repeat, noisy(presses([600] * 19 + [280])))
        self.assertEqual(c.result("Repeatability"), "inconclusive")
        self.assertIn("19", c.measured("Repeatability"))

    def test_twenty_matching_presses_pass(self):
        c = Capture(stage1.measure_repeat, noisy(presses([600] * 20)))
        self.assertEqual(c.result("Repeatability"), "PASS")

    def test_twenty_detected_presses_with_one_shallow_fail(self):
        c = Capture(stage1.measure_repeat, noisy(presses([600] * 19 + [320])))
        self.assertEqual(c.result("Repeatability"), "FAIL")


class Taps(unittest.TestCase):
    def test_fifty_taps_pass(self):
        c = Capture(stage1.measure_taps, noisy(taps(50)))
        self.assertEqual(c.result("Rapid tap x50"), "PASS")

    def test_extra_taps_do_not_pass(self):
        c = Capture(stage1.measure_taps, noisy(taps(51)))
        self.assertNotEqual(c.result("Rapid tap x50"), "PASS")
        self.assertIn("51 taps", c.measured("Rapid tap x50"))


class Timeline(unittest.TestCase):
    def test_csv_keeps_device_indices_across_a_dropped_sample(self):
        c = Capture(stage1.measure_taps, noisy(taps(50)), drop={1500})
        indices = [int(r[0]) for r in c.csv[1:]]
        self.assertEqual(indices[1499:1501], [1499, 1501])

    def test_dropped_sample_makes_a_passing_capture_inconclusive(self):
        c = Capture(stage1.measure_taps, noisy(taps(50)), drop={1500})
        self.assertEqual(c.result("Rapid tap x50"), "inconclusive")

    def test_late_samples_make_a_passing_capture_inconclusive(self):
        c = Capture(stage1.measure_repeat, noisy(presses([600] * 20)), late=3)
        self.assertEqual(c.result("Repeatability"), "inconclusive")

    def test_csv_says_how_many_samples_were_late_or_dropped(self):
        c = Capture(stage1.measure_taps, noisy(taps(50)), drop={1500, 1501}, late=3)
        self.assertIn("'late': '3', 'dropped': '2'", c.settings)


if __name__ == "__main__":
    unittest.main()
