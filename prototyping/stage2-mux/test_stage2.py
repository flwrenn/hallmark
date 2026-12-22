"""Synthetic-trace checks for stage2.py's grading. No hardware.

    python3 -m unittest discover -s prototyping/stage2-mux
"""

import argparse
import contextlib
import csv
import io
import math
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

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import stage2  # noqa: E402

INFO = {"scan": "0-1-2-3-4-5", "settle_us": "0", "acq_us": "3", "oversampling": "4"}
ACQ_US = 3
with open(os.path.join(HERE, "src", "main.c")) as main_c:
    PRIME_US = int(re.search(r"#define STEP_PRIME_US\s+(\d+)", main_c.read()).group(1))
STEP_SIGMA = 1.5


class FakeBoard(stage2.Board):
    """Answers set, step, and stream the way the app does, from a synthetic model."""

    def __init__(self, frames=(), step=None, drop=(), short=(), late=0):
        self.port = "fake"
        self.frames = frames
        self.step_model = step
        self.drop = drop
        self.short = short
        self.late = late
        self.settle = 0
        self.os = int(INFO["oversampling"])
        self.step_os = set()
        self.lines = deque()

    def send(self, line):
        cmd, *args = line.split()
        if cmd == "set":
            setattr(self, args[0], int(args[1]))
            self.lines.append(f"OK,settle_us={self.settle},acq_us=3,oversampling={self.os}")
        elif cmd == "step":
            self.step_os.add(self.os)
            src, dst, n = map(int, args)
            to_mean, from_mean = self.step_model(src, dst, self.settle)
            self.lines.append(f"STEP,from={src},to={dst},settle_us={self.settle},n={n},"
                              f"from_mean={from_mean:.3f},to_mean={to_mean:.3f},"
                              f"to_sigma={STEP_SIGMA},to_min=0,to_max=0")
        elif cmd == "stream":
            n = len(self.frames)
            self.lines.append(f"STREAM_START,rate_hz=1000,n={n}")
            for i, (scan_ns, conv_ns, raw) in enumerate(self.frames):
                raw = raw[:-1] if i in self.short else raw
                if i not in self.drop:
                    self.lines.append(f"F,{i},{scan_ns},{conv_ns}," + ",".join(map(str, raw)))
            self.lines.append(f"STREAM_END,n={n},late={self.late}")

    def read_line(self, timeout):
        return self.lines.popleft()


def run(measure, board, info=INFO, **opts):
    """Runs one measurement against board and returns its rows by metric and its CSV rows."""
    with tempfile.TemporaryDirectory() as out:
        args = argparse.Namespace(yes=True, seconds=None, out=out, step_n=200, src=None,
                                  dst=None, key=None, near=None)
        vars(args).update(opts)
        with contextlib.redirect_stdout(io.StringIO()):
            rows = measure(board, info, args)
        (name,) = os.listdir(out)
        with open(os.path.join(out, name)) as f:
            table = list(csv.reader(line for line in f if not line.startswith("#")))
    return {r.metric: r for r in rows}, table


def scans(scan_ns, conv_ns, n=2000):
    return [(scan_ns, conv_ns, [2000] * 6)] * n


class Scan(unittest.TestCase):
    def grade(self, frames):
        rows, _ = run(stage2.measure_scan, FakeBoard(frames))
        return rows["18-key scan time"]

    def test_fast_scan_passes_on_the_three_mux_arithmetic(self):
        row = self.grade(scans(60_000, 30_000))
        self.assertEqual(row.result, "PASS")
        self.assertIn("120.0 us by arithmetic", row.measured)

    def test_one_slow_scan_grades_the_row(self):
        frames = scans(60_000, 30_000)
        frames[700] = (300_000, 150_000, [2000] * 6)
        self.assertEqual(self.grade(frames).result, "between")

    def test_slow_scan_fails(self):
        self.assertEqual(self.grade(scans(500_000, 300_000)).result, "FAIL")


def first_order(levels, tau_us, acq_us=ACQ_US):
    """A MUX output that moves from the previous channel's level toward the new one with time
    constant tau_us, sampled at the end of the settle delay plus the acquisition time. The from
    reading is primed for the app's STEP_PRIME_US after the previous step's to channel."""
    def model(src, dst, settle_us):
        tau = tau_us(src, dst) if callable(tau_us) else tau_us
        left = math.exp(-(settle_us + acq_us) / tau)
        primed = math.exp(-(PRIME_US + acq_us) / tau)
        return (levels[dst] + (levels[src] - levels[dst]) * left,
                levels[src] + (levels[dst] - levels[src]) * primed)
    return model


def settle_row(model, src=0, dst=1, acq_us=ACQ_US):
    info = {**INFO, "acq_us": str(acq_us)}
    rows, _ = run(stage2.measure_settle, FakeBoard(step=model), info, src=src, dst=dst)
    return rows["MUX settling"]


class Settle(unittest.TestCase):
    levels = {0: 2800, 1: 2000}

    def test_fast_settling_passes(self):
        row = settle_row(first_order(self.levels, 0.5))
        self.assertEqual(row.result, "PASS")
        self.assertTrue(row.measured.startswith("4 us from switch to sample: 1 us programmed"))

    def test_settling_between_the_lines_reads_between(self):
        # 800 counts * exp(-(s + 3) / 2) <= 1 needs s >= 10.4, so 12 us is the first swept value.
        row = settle_row(first_order(self.levels, 2.0))
        self.assertEqual(row.result, "between")
        self.assertTrue(row.measured.startswith("15 us from switch to sample: 12 us programmed"))

    def test_the_acquisition_time_counts_toward_settling(self):
        # 800 counts * exp(-(s + 3) / 1) <= 1 needs s >= 3.7: a 4 us delay, 7 us to the sample.
        row = settle_row(first_order(self.levels, 1.0))
        self.assertEqual(row.result, "between")
        self.assertTrue(row.measured.startswith("7 us from switch to sample: 4 us programmed"))

    def test_settling_just_inside_the_fail_line_reads_between(self):
        # 800 counts * exp(-(s + 3) / 2.9) <= 1 needs s >= 16.4. The fixed sweep jumps from 15
        # to 20 us (23 us to the sample); the 17 us point puts the sample on the 20 us line.
        row = settle_row(first_order(self.levels, 2.9))
        self.assertEqual(row.result, "between")
        self.assertTrue(row.measured.startswith("20 us from switch to sample: 17 us programmed"))

    def test_settling_at_the_first_delay_passes_under_the_shortest_acquisition(self):
        # 800 counts * exp(-3 / 0.3) is under 1 count, so the 0 us delay is already settled.
        row = settle_row(first_order(self.levels, 0.3))
        self.assertEqual(row.result, "PASS")
        self.assertTrue(row.measured.startswith("3 us from switch to sample: 0 us programmed"))

    def test_settling_at_the_first_delay_is_not_graded_under_a_longer_acquisition(self):
        for acq in (5, 10, 40):
            with self.subTest(acq=acq):
                row = settle_row(first_order(self.levels, 0.3, acq), acq_us=acq)
                self.assertEqual(row.result, "inconclusive")
                self.assertIn(f"the {acq} us acquisition time", row.measured)
                self.assertIn("--acq 3", row.measured)

    def test_a_delay_the_sweep_brackets_is_graded_under_a_longer_acquisition(self):
        # 800 counts * exp(-(s + 10) / 2) <= 1 needs s >= 3.4: a 4 us delay, 14 us to the sample.
        row = settle_row(first_order(self.levels, 2.0, 10), acq_us=10)
        self.assertEqual(row.result, "between")
        self.assertTrue(row.measured.startswith("14 us from switch to sample: 4 us programmed"))

    def test_slow_settling_fails(self):
        self.assertEqual(settle_row(first_order(self.levels, 5.0)).result, "FAIL")

    def test_still_off_at_the_longest_delay_fails(self):
        row = settle_row(first_order(self.levels, 30.0))
        self.assertEqual(row.result, "FAIL")
        self.assertIn("still off after 100 us", row.measured)

    def test_the_slower_direction_sets_the_result(self):
        row = settle_row(first_order(self.levels, lambda src, dst: 0.5 if src == 0 else 2.0))
        self.assertEqual(row.result, "between")
        self.assertIn("ch0->ch1 1 us, ch1->ch0 12 us", row.measured)

    def test_an_off_reading_at_a_long_delay_moves_the_result_past_it(self):
        fast = first_order(self.levels, 0.5)

        def model(src, dst, settle_us):
            to_mean, from_mean = fast(src, dst, settle_us)
            return to_mean + (5 if settle_us == 50 else 0), from_mean

        row = settle_row(model)
        self.assertEqual(row.result, "FAIL")
        self.assertTrue(row.measured.startswith("73 us from switch to sample: 70 us programmed"))

    def test_a_key_not_held_far_off_is_not_graded(self):
        row = settle_row(first_order({0: 2100, 1: 2000}, 0.5))
        self.assertEqual(row.result, "inconclusive")
        self.assertIn("100 counts apart", row.measured)

    def test_the_settle_csv_records_the_1x_it_ran_at(self):
        with tempfile.TemporaryDirectory() as out:
            args = argparse.Namespace(yes=True, out=out, step_n=200, src=0, dst=1)
            with contextlib.redirect_stdout(io.StringIO()):
                stage2.measure_settle(FakeBoard(step=first_order(self.levels, 0.5)), INFO, args)
            (name,) = os.listdir(out)
            with open(os.path.join(out, name)) as f:
                first = f.readline()
        self.assertIn("'oversampling': '1'", first)

    def test_the_sweep_runs_at_1x_and_restores_the_settings(self):
        board = FakeBoard(step=first_order(self.levels, 0.5))
        run(stage2.measure_settle, board, src=0, dst=1)
        self.assertEqual(board.step_os, {1})
        self.assertEqual(board.settle, int(INFO["settle_us"]))
        self.assertEqual(board.os, int(INFO["oversampling"]))


def key_presses(count, rest=2000, depth=800, hold=1000):
    """Key depth per ms from 0 to 1: one hands-off second, then count presses."""
    trace = [0.0] * 1000
    for _ in range(count):
        trace += [i / 50 for i in range(50)] + [1.0] * hold + [1 - i / 50 for i in range(50)]
        trace += [0.0] * 500
    return trace


def frames_from(columns, seed=1):
    rng = random.Random(seed)
    return [(60_000, 30_000, [round(col[i] + rng.gauss(0, 2)) for col in columns])
            for i in range(len(columns[0]))]


def crosstalk_frames(presses=5, near_shift=0.0, far_shift=0.0, key_sign=1):
    depth = key_presses(presses)
    key = [2000 + key_sign * 800 * d for d in depth]
    near = [2000 + near_shift * d for d in depth]
    far = [2000 + far_shift * d for d in depth]
    return frames_from([key, far, near, far, far, far])


def crosstalk_rows(frames, near=(2,), **board):
    rows, _ = run(stage2.measure_crosstalk, FakeBoard(frames, **board), key=0, near=list(near))
    return rows


class Crosstalk(unittest.TestCase):
    def test_small_shifts_pass_both_rows(self):
        rows = crosstalk_rows(crosstalk_frames(near_shift=1.5, far_shift=1.0))
        self.assertEqual(rows["Electrical crosstalk"].result, "PASS")
        self.assertEqual(rows["Magnetic crosstalk at 19mm"].result, "PASS")

    def test_a_large_near_shift_fails_magnetic_only(self):
        rows = crosstalk_rows(crosstalk_frames(near_shift=12, far_shift=1.0))
        self.assertEqual(rows["Magnetic crosstalk at 19mm"].result, "FAIL")
        self.assertEqual(rows["Electrical crosstalk"].result, "PASS")

    def test_a_far_shift_between_the_lines_reads_between(self):
        rows = crosstalk_rows(crosstalk_frames(far_shift=8))
        self.assertEqual(rows["Electrical crosstalk"].result, "between")
        self.assertIn("8.", rows["Electrical crosstalk"].measured)

    def test_a_sensor_whose_output_falls_on_press_is_graded_the_same(self):
        rows = crosstalk_rows(crosstalk_frames(near_shift=12, key_sign=-1))
        self.assertEqual(rows["Magnetic crosstalk at 19mm"].result, "FAIL")

    def test_too_few_presses_are_not_graded(self):
        rows = crosstalk_rows(crosstalk_frames(presses=2))
        self.assertEqual(rows["Electrical crosstalk"].result, "inconclusive")
        self.assertEqual(rows["Magnetic crosstalk at 19mm"].result, "inconclusive")

    def test_no_near_channel_leaves_magnetic_ungraded(self):
        rows = crosstalk_rows(crosstalk_frames(), near=())
        self.assertEqual(rows["Magnetic crosstalk at 19mm"].result, "inconclusive")
        self.assertEqual(rows["Electrical crosstalk"].result, "PASS")

    def test_a_near_channel_scanned_right_after_the_key_is_refused(self):
        for key, near in ((0, [1]), (5, [0])):
            with self.subTest(key=key), self.assertRaises(SystemExit) as refused:
                run(stage2.measure_crosstalk, FakeBoard(crosstalk_frames()), key=key, near=near)
            self.assertIn(f"ch{near[0]}", str(refused.exception.code))

    def test_a_dropped_scan_makes_the_rows_inconclusive(self):
        rows = crosstalk_rows(crosstalk_frames(), drop={3000})
        self.assertEqual(rows["Electrical crosstalk"].result, "inconclusive")

    def test_a_short_frame_counts_as_dropped(self):
        rows = crosstalk_rows(crosstalk_frames(), short={3000})
        self.assertEqual(rows["Electrical crosstalk"].result, "inconclusive")
        self.assertEqual(rows["Magnetic crosstalk at 19mm"].result, "inconclusive")


def sequence(order, rest=2000, depth=800):
    """One column per channel; the keys in order are pressed one after another."""
    columns = [[float(rest)] * 1000 for _ in range(6)]
    for key in order:
        press = [i / 50 for i in range(50)] + [1.0] * 800 + [1 - i / 50 for i in range(50)]
        press += [0.0] * 300
        for ch in range(6):
            columns[ch] += [rest + (depth * d if ch == key else 0) for d in press]
    return columns


def channels_row(columns):
    rows, _ = run(stage2.measure_channels, FakeBoard(frames_from(columns)))
    return rows["Channels independent (#19)"]


class Channels(unittest.TestCase):
    def test_each_key_in_order_passes(self):
        row = channels_row(sequence(range(6)))
        self.assertEqual(row.result, "PASS")
        self.assertIn("6 of 6 channels", row.measured)

    def test_swapped_address_lines_fail_on_order(self):
        row = channels_row(sequence([0, 2, 1, 3, 4, 5]))
        self.assertEqual(row.result, "FAIL")
        self.assertIn("channel order", row.measured)

    def test_a_stuck_high_address_line_fails(self):
        columns = sequence(range(6))
        columns[4], columns[5] = columns[0], columns[1]
        row = channels_row(columns)
        self.assertEqual(row.result, "FAIL")
        self.assertIn("ch4 moved", row.measured)

    def test_a_channel_with_no_press_fails(self):
        row = channels_row(sequence([0, 1, 2, 4, 5]))
        self.assertEqual(row.result, "FAIL")
        self.assertIn("no press on ch3", row.measured)


class Timeline(unittest.TestCase):
    def test_csv_keeps_device_indices_across_a_dropped_scan(self):
        _, table = run(stage2.measure_scan, FakeBoard(scans(60_000, 30_000), drop={1500}))
        indices = [int(r[0]) for r in table[1:]]
        self.assertEqual(indices[1499:1501], [1499, 1501])
        self.assertEqual(table[0], ["t_ms", "scan_ns", "conv_ns", "ch0", "ch1", "ch2", "ch3",
                                    "ch4", "ch5"])

    def test_a_recording_says_how_many_scans_were_late_or_dropped(self):
        with tempfile.TemporaryDirectory() as out, contextlib.redirect_stdout(io.StringIO()):
            args = argparse.Namespace(yes=True, seconds=None, out=out)
            board = FakeBoard(scans(60_000, 30_000), drop={1500, 1501}, late=3)
            self.assertEqual(stage2.measure_record(board, INFO, args), [])
            with open(os.path.join(out, *os.listdir(out))) as f:
                self.assertIn("'late': '3', 'dropped': '2'", f.readline())


if __name__ == "__main__":
    unittest.main()
