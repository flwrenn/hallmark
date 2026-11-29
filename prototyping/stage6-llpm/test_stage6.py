"""Checks stage6.py's grading against made-up RUN replies. No hardware.

    python3 -m unittest discover -s prototyping/stage6-llpm
"""

import argparse
import contextlib
import glob
import io
import json
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

try:
    import serial  # noqa: F401
except ImportError:
    stub = types.ModuleType("serial")
    stub.tools = types.ModuleType("serial.tools")
    stub.tools.list_ports = types.ModuleType("serial.tools.list_ports")
    sys.modules.update({"serial": stub, "serial.tools": stub.tools,
                        "serial.tools.list_ports": stub.tools.list_ports})

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stage6  # noqa: E402


def run(interval_us=1000, expected=10000, lost=0, **over):
    """A RUN reply for a window of expected ticks at interval_us per connection event."""
    events = expected * 1000 // interval_us
    reply = {
        "expected": expected, "received": expected - lost, "stray": 0, "src_dropped": lost,
        "rx_span_us": expected * 1000, "max_gap_us": 1100, "reports": events + 1,
        "events": events, "event_span_us": events * interval_us, "crc_ok": events, "crc_err": 0,
        "nak": 0, "rx_timeout": 0, "rssi_err": 0, "rssi": -40, "timed_out": 0, "connected": 1,
        "gaps_ms": [0, expected - 1] + [0] * 8,
        "channel_missed": [0] * 37, "channel_events": [events // 37] * 37, "miss_at": [],
        "missed": 0,
    }
    reply.update(over)
    return reply


def results(runs):
    return {row.metric: row.result for row in stage6.grade_runs(runs)}


class GradeRuns(unittest.TestCase):
    def test_clean_llpm_link_passes_both_rows(self):
        self.assertEqual(results([run(), run()]),
                         {"Connection interval": "PASS", "Packet delivery": "PASS"})

    def test_fallback_to_7500_us_fails_the_interval(self):
        self.assertEqual(results([run(interval_us=7500)])["Connection interval"], "FAIL")

    def test_interval_between_the_two_is_neither(self):
        self.assertEqual(results([run(interval_us=2000)])["Connection interval"], "between")

    def test_delivery_is_graded_on_the_worst_run(self):
        self.assertEqual(results([run(), run(lost=10)])["Packet delivery"], "between")
        self.assertEqual(results([run(), run(lost=101)])["Packet delivery"], "FAIL")
        self.assertEqual(results([run(lost=9)])["Packet delivery"], "PASS")

    def test_exactly_999_per_mille_is_not_a_pass(self):
        self.assertEqual(results([run(lost=10)])["Packet delivery"], "between")

    def test_no_events_makes_the_interval_inconclusive(self):
        empty = run(events=0, reports=0, event_span_us=0)
        self.assertEqual(results([empty])["Connection interval"], "inconclusive")

    def test_a_dropped_link_fails_delivery_whatever_arrived(self):
        dropped = run(lost=5, connected=0)
        self.assertEqual(results([run(), dropped])["Packet delivery"], "FAIL (see run notes)")

    def test_an_early_ended_window_stays_out_of_the_percentage(self):
        rows = stage6.grade_runs([run(), run(lost=9950, timed_out=1)])
        self.assertIn("10000/10000 (100.000%)", rows[1].measured)
        self.assertIn("1 of 2 windows ended early", rows[1].measured)

    def test_no_complete_window_reports_no_percentage(self):
        rows = stage6.grade_runs([run(lost=9950, connected=0)])
        self.assertEqual(rows[1].measured,
                         "no window ran to its end; 1 of 1 windows ended early")


class Summarize(unittest.TestCase):
    def test_intact_is_missed_reports_over_all_reports(self):
        s = stage6.summarize(run(crc_err=4, rx_timeout=2, missed=5))
        self.assertAlmostEqual(s["intact"], 1 - 5 / 10001)

    def test_loss_the_sender_did_not_skip_is_a_problem(self):
        s = stage6.summarize(run(lost=4, src_dropped=1))
        self.assertIn("3 packets lost that the sender did not skip", s["problems"])

    def test_a_skip_count_past_the_window_is_a_problem(self):
        s = stage6.summarize(run(lost=4, src_dropped=9))
        self.assertTrue(any("runs past the window" in p for p in s["problems"]))

    def test_an_incomplete_window_makes_no_claim_about_skips(self):
        s = stage6.summarize(run(lost=9950, src_dropped=0, connected=0))
        self.assertEqual(s["problems"], ["link dropped"])
        self.assertFalse(s["complete"])

    def test_missing_event_reports_are_a_problem(self):
        s = stage6.summarize(run(reports=9990))
        self.assertIn("11 event reports missing", s["problems"])

    def test_clean_run_has_no_problems(self):
        self.assertEqual(stage6.summarize(run())["problems"], [])


class Channels(unittest.TestCase):
    def test_mask_leaves_out_ranges_and_single_channels(self):
        self.assertEqual(stage6.channel_mask(""), 0x1FFFFFFFFF)
        self.assertEqual(stage6.channel_mask("24-33"), 0x1C00FFFFFF)
        self.assertEqual(stage6.channel_mask("0,36"), 0x0FFFFFFFFE)

    def test_adapt_leaves_out_channels_above_the_threshold(self):
        noisy = run(channel_missed=[0] * 27 + [9, 2, 30] + [0] * 7)
        self.assertEqual(stage6.adapted_avoid([noisy], 0.01), "27,29")

    def test_adapt_keeps_ten_channels_and_drops_the_worst_first(self):
        awful = run(channel_missed=list(range(100, 137)))
        self.assertEqual(stage6.adapted_avoid([awful], 0.01),
                         ",".join(str(c) for c in range(10, 37)))

    def test_adapt_on_a_clean_link_avoids_nothing(self):
        self.assertEqual(stage6.adapted_avoid([run()], 0.01), "")


class LostLink:
    """A central whose link drops in its second window and does not come back."""

    def __init__(self):
        self.windows = 0

    def info(self):
        return {"ready": "1" if self.windows < 2 else "0", "reported_interval_us": "4161250",
                "tx_phy": "2", "rx_phy": "2", "security": "2", "tx_dbm": "8", "lfclk": "xtal",
                "connects": "1"}

    def ask(self, command, tag, timeout=5):
        return {"mask": "1fffffffff", "n": "100", "answered": "100", "min_us": "920",
                "mean_us": "950", "max_us": "970"}

    def run(self, packets):
        self.windows += 1
        return run() if self.windows < 2 else run(lost=9950, connected=0)

    def close(self):
        pass


class Measure(unittest.TestCase):
    def test_a_link_that_does_not_come_back_keeps_its_windows(self):
        printed = io.StringIO()
        with tempfile.TemporaryDirectory() as out:
            args = argparse.Namespace(port="central", wait=0, avoid="", adapt=False,
                                      control=False, runs=3, packets=10000, pings=100,
                                      label="lost", out=out)
            with mock.patch.object(stage6, "Board", lambda port: LostLink()), \
                    mock.patch.object(stage6.time, "sleep"), \
                    contextlib.redirect_stdout(printed), self.assertRaises(SystemExit):
                stage6.cmd_measure(args)
            with open(glob.glob(os.path.join(out, "lost-*.json"))[0]) as f:
                saved = json.load(f)
        self.assertEqual(len(saved["measurements"][0]["runs"]), 2)
        self.assertEqual(saved["runs_requested"], 3)
        self.assertIn("1 of 2 windows ended early", printed.getvalue())
        self.assertIn("(stopped after 2 of 3 windows)", printed.getvalue())


class Flash(unittest.TestCase):
    def test_a_port_is_refused_while_another_board_is_in_the_bootloader(self):
        args = argparse.Namespace(image="central", uf2=__file__, port="/dev/cu.usbmodem1")
        with tempfile.TemporaryDirectory() as no_board, \
                mock.patch.object(stage6, "volumes", lambda: [no_board]), \
                mock.patch.object(stage6, "zephyr_ports", lambda: {"/dev/cu.usbmodem1": None}), \
                self.assertRaises(SystemExit) as refused:
            stage6.cmd_flash(args)
        self.assertIn("already in the bootloader", str(refused.exception))


class ParseFields(unittest.TestCase):
    def test_reads_key_value_pairs_after_the_tag(self):
        self.assertEqual(stage6.parse_fields("INFO,app=stage6-llpm,role=central"),
                         {"app": "stage6-llpm", "role": "central"})


if __name__ == "__main__":
    unittest.main()
