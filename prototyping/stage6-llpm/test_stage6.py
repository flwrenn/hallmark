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

    def run(self, packets, adaptive=False):
        self.windows += 1
        return run() if self.windows < 2 else run(lost=9950, connected=0)

    def close(self):
        pass


class Measure(unittest.TestCase):
    def test_a_link_that_does_not_come_back_keeps_its_windows(self):
        printed = io.StringIO()
        with tempfile.TemporaryDirectory() as out:
            args = argparse.Namespace(port="central", wait=0, avoid="", adapt=False,
                                      control=False, interleave=False, dual=False, runs=3, packets=10000,
                                      pings=100, label="lost", out=out)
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


class Interleave(unittest.TestCase):
    def measure(self, out, lines):
        class Replay(LostLink):
            run = stage6.Board.run
            read_run = stage6.Board.read_run
            send = mock.Mock()
            read_line = mock.Mock(side_effect=lines)

        board = Replay()
        argv = ["stage6.py", "measure", "--port", "central", "--interleave",
                "--runs", "2", "--out", out]
        with mock.patch.object(stage6, "Board", return_value=board), \
                mock.patch.object(stage6.time, "sleep"), mock.patch.object(sys, "argv", argv):
            stage6.main()
        return [call.args[0] for call in board.send.call_args_list]

    def replies(self, restore_err=0):
        for pair in ((False, True), (True, False)):
            for adaptive in pair:
                if adaptive:
                    yield "MAP,ms=1000,mask=1ffffffffe,reports=990,missed=4,err=0"
                    yield "MAP,ms=2000,mask=1ffffffffc,reports=970,missed=3,err=-5"
                    yield f"ADAPT,decisions=2,changes=1,errors=1,restore_err={restore_err}"
                yield "CHANNELS,c0=0/20"
                yield "MISSES,n=0"
                reply = run(lost=0 if adaptive else 200)
                yield "RUN," + ",".join(f"{k}={v}" for k, v in reply.items() if isinstance(v, int))

    def test_interleaved_windows_keep_order_masks_and_separate_grades(self):
        printed = io.StringIO()
        with tempfile.TemporaryDirectory() as out, contextlib.redirect_stdout(printed):
            commands = self.measure(out, self.replies())
            with open(glob.glob(os.path.join(out, "*.json"))[0]) as f:
                runs = json.load(f)["measurements"][0]["runs"]
        self.assertEqual(commands, ["run 10000", "adaptive 10000", "adaptive 10000", "run 10000"])
        self.assertEqual([r["mode"] for r in runs],
                         ["baseline", "adaptive", "adaptive", "baseline"])
        self.assertEqual([m["mask"] for m in runs[1]["maps"]], ["1ffffffffe", "1ffffffffc"])
        self.assertEqual(runs[1]["maps"][1]["err"], -5)
        self.assertIn("failed map updates: 1", printed.getvalue())
        self.assertIn("19600/20000 (98.000%)", printed.getvalue())
        self.assertIn("20000/20000 (100.000%)", printed.getvalue())

    def test_failed_restore_stops_before_next_baseline_and_saves_the_pair(self):
        with tempfile.TemporaryDirectory() as out, contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaisesRegex(SystemExit, "Channel reset failed"):
                self.measure(out, self.replies(restore_err=-5))
            with open(glob.glob(os.path.join(out, "*.json"))[0]) as f:
                runs = json.load(f)["measurements"][0]["runs"]
        self.assertEqual(len(runs), 2)
        self.assertEqual(runs[1]["adaptation"]["restore_err"], -5)


class Dual(unittest.TestCase):
    def setUp(self):
        out = tempfile.TemporaryDirectory()
        self.addCleanup(out.cleanup)
        self.out = out.name
        self.printed = io.StringIO()
        self.port = mock.Mock()

    def measure(self, replies, *options):
        argv = ["stage6.py", "measure", "--dual", "--port", "central", "--runs", "1",
                "--out", self.out, *options]
        self.port.readline.side_effect = replies
        with mock.patch.object(stage6.serial, "Serial", return_value=self.port, create=True), \
                mock.patch.object(stage6.time, "sleep"), mock.patch.object(sys, "argv", argv), \
                contextlib.redirect_stdout(self.printed), contextlib.redirect_stderr(io.StringIO()):
            stage6.main()

    def saved(self):
        with open(glob.glob(os.path.join(self.out, "*.json"))[0]) as f:
            return json.load(f)["measurements"][0]["runs"]

    def info(self, power=8):
        return (f"INFO,ready=1,links=2,tx_dbm={power},peer=A,second_peer=B,"
                "reported_interval_us=4161250,second_reported_interval_us=4161250").encode()

    def window(self, peer, handle, finished=1, err=0, **kwargs):
        yield (f"LINK,peer={peer},handle={handle},interval_err={err},start_seq=42,"
               f"finished={finished}").encode()
        yield b"GAPS,ms0=0,ms1=10"
        yield b"CHANNELS,c0=0/20"
        yield b"MISSES,n=0"
        reply = run(**kwargs)
        yield ("RUN," + ",".join(f"{k}={v}" for k, v in reply.items()
                                 if isinstance(v, int))).encode()

    def test_both_intervals_and_delivery_follow_peer_across_swapped_handles(self):
        self.measure([self.info(), *self.window("A", 5),
                      *self.window("B", 42, interval_us=2000, lost=5000),
                      self.info(), *self.window("B", 5, interval_us=2000, lost=5000),
                      *self.window("A", 42)], "--runs", "2")
        self.assertEqual([call.args[0] for call in self.port.write.call_args_list],
                         [b"\n", b"info\n", b"dual 10000\n", b"info\n", b"dual 10000\n"])
        runs = self.saved()
        self.assertEqual([(r["peer"], r["pair"], r["interval_us"], r["delivery"]) for r in runs],
                         [("A", 1, 1000, 1), ("B", 1, 2000, .5),
                          ("B", 2, 2000, .5), ("A", 2, 1000, 1)])
        self.assertIn("20000/20000 (100.000%)", self.printed.getvalue())
        self.assertIn("10000/20000 (50.000%)", self.printed.getvalue())

    def test_one_interrupted_link_invalidates_both_rates_and_keeps_each_count(self):
        self.measure([self.info(), *self.window("A", 5),
                      *self.window("B", 42, finished=0, lost=500, connected=0)])
        self.assertEqual([(r["received"], r["delivery"]) for r in self.saved()],
                         [(10000, None), (9500, None)])
        self.assertNotIn("PASS", self.printed.getvalue())
        self.assertIn("link dropped", self.printed.getvalue())
        self.assertIn("no complete pair", self.printed.getvalue())
        self.assertNotIn("ended early", self.printed.getvalue())

    def test_dual_grades_observed_spacing_even_when_both_counters_advance_at_1ms(self):
        self.measure([self.info(), *self.window("A", 5, reports=5001, lost=5000),
                      *self.window("B", 42)])
        a, b = self.saved()
        self.assertEqual((a["interval_us"], b["interval_us"]), (2000, 1000))
        self.assertEqual((a["scheduled_interval_us"], b["scheduled_interval_us"]), (1000, 1000))
        self.assertIn("5000 event reports missing", self.printed.getvalue())
        self.assertIn("between", self.printed.getvalue())
        self.assertIn("scheduled 1000.0 us", self.printed.getvalue())
        self.assertEqual(stage6.summarize(run(reports=5001))["interval_us"], 1000)

    def test_failed_interval_request_still_measures_fallback_and_missing_reports(self):
        self.measure([self.info(), *self.window("A", 5, err=-5, interval_us=10000),
                      *self.window("B", 42, reports=0, events=0)])
        a, b = self.saved()
        self.assertEqual(a["interval_us"], 10000)
        self.assertIsNone(b["interval_us"])
        self.assertIn("1 ms request failed (-5)", self.printed.getvalue())
        self.assertIn("inconclusive", self.printed.getvalue())

    def test_incomplete_serial_pair_is_saved_without_a_pass(self):
        with self.assertRaises(TimeoutError):
            self.measure([self.info(), *self.window("A", 5), TimeoutError()])
        self.assertFalse(self.saved()[0]["pair_complete"])
        self.assertNotIn("PASS", self.printed.getvalue())

    def test_rejects_duplicate_peer_or_handle(self):
        for peer, handle in (("A", 42), ("B", 5)):
            with self.assertRaises(SystemExit):
                self.measure([self.info(), *self.window("A", 5), *self.window(peer, handle)])
        self.assertNotIn("PASS", self.printed.getvalue())

    def test_rejects_short_windows_or_single_link_options_before_opening_port(self):
        for options in (("--packets", "9999"), ("--runs", "0"), ("--adapt",),
                        ("--control",), ("--interleave",), ("--avoid", "1")):
            with self.assertRaises(SystemExit):
                self.measure([], *options)
        self.port.write.assert_not_called()

    def test_requires_two_link_central_at_full_power(self):
        for info in (self.info(0), b"INFO,ready=1,tx_dbm=8"):
            with self.assertRaises(SystemExit):
                self.measure([info])
        self.assertNotIn(mock.call(b"dual 10000\n"), self.port.write.call_args_list)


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
