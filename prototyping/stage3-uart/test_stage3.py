"""Checks stage3.py's grading against made-up RUN replies. No hardware.

    python3 -m unittest discover -s prototyping/stage3-uart
"""

import os
import sys
import types
import unittest

try:
    import serial  # noqa: F401
except ImportError:
    stub = types.ModuleType("serial")
    stub.tools = types.ModuleType("serial.tools")
    stub.tools.list_ports = types.ModuleType("serial.tools.list_ports")
    sys.modules.update({"serial": stub, "serial.tools": stub.tools,
                        "serial.tools.list_ports": stub.tools.list_ports})

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stage3  # noqa: E402


def run(packets=100000, lost=0, **over):
    """A RUN reply for a window of packets ticks starting at tick 5000."""
    reply = {
        "packets": packets, "received": packets - lost, "mismatched": 0, "out_of_order": 0,
        "rejected": 0, "rx_errors": 0, "first_tick": 5000, "last_tick": 5000 + packets - 1,
        "close_tick": 5000 + packets - 1, "src_skipped": 0, "max_gap_us": 1037, "timed_out": 0,
    }
    reply.update(over)
    return reply


def result(runs):
    (row,) = stage3.grade_runs(runs)
    return row.result


class GradeRuns(unittest.TestCase):
    def test_clean_link_passes(self):
        self.assertEqual(result([run(), run()]), "PASS")

    def test_loss_between_the_lines_is_neither(self):
        self.assertEqual(result([run(lost=50)]), "between")

    def test_loss_over_a_tenth_of_a_percent_fails(self):
        self.assertEqual(result([run(lost=101)]), "FAIL")

    def test_graded_on_the_worst_window(self):
        self.assertEqual(result([run(), run(lost=200), run()]), "FAIL")

    def test_window_that_ended_early_fails_and_is_not_a_rate(self):
        row, = stage3.grade_runs([run(), run(received=40000, timed_out=1)])
        self.assertEqual(row.result, "FAIL (see run notes)")
        self.assertIn("1 of 2 windows ended early", row.measured)
        self.assertIn("0/100000", row.measured)

    def test_no_frames_at_all_fails(self):
        self.assertEqual(result([run(received=0, timed_out=1)]), "FAIL (see run notes)")

    def test_crc_false_pass_is_flagged_and_counted_apart_from_rejects(self):
        row, = stage3.grade_runs([run(lost=1, mismatched=1, rejected=2)])
        self.assertEqual(row.result, "PASS (see run notes)")
        self.assertIn("2 rejected, 1 CRC false passes", row.measured)

    def test_lost_last_tick_warns_about_the_skip_count(self):
        problems = stage3.summarize(run(lost=1, close_tick=5000 + 100000))["problems"]
        self.assertTrue(any("last tick was lost" in p for p in problems))


class FindCentral(unittest.TestCase):
    def test_matches_only_the_stage3_central(self):
        self.assertTrue(stage3.is_central({"app": "stage3-uart", "role": "central"}))
        self.assertFalse(stage3.is_central({"app": "stage6-llpm", "role": "central"}))
        self.assertFalse(stage3.is_central({"app": "stage3-uart", "role": "peripheral"}))


if __name__ == "__main__":
    unittest.main()
