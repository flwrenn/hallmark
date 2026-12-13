"""Checks Stage 3 measurement output and grading with made-up replies. No hardware.

    python3 -m unittest discover -s prototyping/stage3-uart
"""

import io
import json
import os
import sys
import tempfile
import types
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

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


class Measure(unittest.TestCase):
    def test_timed_out_window_reports_rx_restart_failure_after_info(self):
        stdout = io.StringIO()
        with tempfile.TemporaryDirectory() as out, redirect_stdout(stdout):
            args = types.SimpleNamespace(port="test", packets=100, runs=1, label="test", out=out)
            with patch.object(stage3.stage6.serial, "Serial", create=True) as serial:
                serial.return_value.readline.side_effect = [
                    b"INFO,app=stage3-uart,role=central,transport_err=0,rx_restart_failed=0\n",
                    b"RUN,packets=100,received=0,mismatched=0,out_of_order=0,rejected=0,"
                    b"rx_errors=1,rx_restart_failed=1,first_tick=0,last_tick=0,close_tick=0,"
                    b"src_skipped=0,max_gap_us=0,timed_out=1\n",
                ]
                stage3.cmd_measure(args)
            (path,) = Path(out).glob("*.json")
            report = json.loads(path.read_text())

        self.assertEqual(report["info"]["rx_restart_failed"], "0")
        count = report["runs"][0]["rx_restart_failed"]
        self.assertIs(type(count), int)
        self.assertEqual(count, 1)
        self.assertIn("UART RX restart refused (1 total, reception is off)", stdout.getvalue())


class Latency(unittest.TestCase):
    def measure(self, *replies):
        stdout = io.StringIO()
        with tempfile.TemporaryDirectory() as out, redirect_stdout(stdout):
            argv = ["stage3.py", "latency", "--port", "test", "--pings", str(len(replies)),
                    "--out", out]
            with patch.object(sys, "argv", argv), \
                    patch.object(stage3.stage6.serial, "Serial", create=True) as serial:
                serial.return_value.readline.side_effect = [
                    b"INFO,app=stage3-uart,role=central,transport_err=0\n", *replies,
                ]
                stage3.main()
                commands = [call.args[0] for call in serial.return_value.write.call_args_list]
                self.assertEqual(commands.count(b"ping\n"), len(replies))
            (path,) = Path(out).glob("*.json")
            return stdout.getvalue(), json.loads(path.read_text())

    def test_only_matched_echoes_contribute_to_round_trip_times(self):
        output, report = self.measure(
            b"PING,seq=1,send_err=0,timed_out=0,mismatched=1,rtt_us=900\n",
            b"PING,seq=2,send_err=0,timed_out=1,mismatched=2\n",
            b"PING,seq=3,send_err=-16,timed_out=0,mismatched=0\n",
            b"PING,seq=4,send_err=0,timed_out=0,mismatched=0,rtt_us=1500\n",
        )
        self.assertIn("2/4 matched, timeouts=1, send errors=1, mismatched replies=3", output)
        self.assertIn("round trip (us)  min 900, mean 1200.0, max 1500", output)
        self.assertIn("Scan-to-decode latency remains unmeasured", output)
        self.assertEqual(report["pings_requested"], 4)
        self.assertEqual(report["pings"][2]["send_err"], -16)
        self.assertEqual(report["pings"][3]["rtt_us"], 1500)

    def test_no_echo_has_no_latency_or_grade(self):
        output, report = self.measure(b"PING,seq=1,send_err=0,timed_out=1,mismatched=0\n")
        self.assertIn("0/1 matched", output)
        self.assertIn("No round-trip timing available", output)
        self.assertNotIn("PASS", output)
        self.assertNotIn("rtt_us", report["pings"][0])


class FindCentral(unittest.TestCase):
    def test_matches_only_the_stage3_central(self):
        self.assertTrue(stage3.is_central({"app": "stage3-uart", "role": "central"}))
        self.assertFalse(stage3.is_central({"app": "stage6-llpm", "role": "central"}))
        self.assertFalse(stage3.is_central({"app": "stage3-uart", "role": "peripheral"}))


if __name__ == "__main__":
    unittest.main()
