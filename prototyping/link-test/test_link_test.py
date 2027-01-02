"""Checks link_test.py against made-up logs and made-up boards. No hardware, no sound.

    python3 -m unittest discover -s prototyping/link-test
"""

import contextlib
import io
import os
import random
import sys
import tempfile
import types
import unittest
from unittest import mock

try:
    import serial  # noqa: F401
except ImportError:
    stub = types.ModuleType("serial")
    stub.SerialException = type("SerialException", (OSError,), {})
    stub.tools = types.ModuleType("serial.tools")
    stub.tools.list_ports = types.ModuleType("serial.tools.list_ports")
    sys.modules.update({"serial": stub, "serial.tools": stub.tools,
                        "serial.tools.list_ports": stub.tools.list_ports})

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import link_test  # noqa: E402

ORDERS = ((0, 1, 3, 2), (1, 2, 0, 3), (2, 3, 1, 0), (3, 0, 2, 1))


def window_line(n, failed=0, empty=0, lost=0, **over):
    """What the central logs for window n, with the faults given in events and packets."""
    limit, size = link_test.SETTINGS[ORDERS[n // 4 % 4][n % 4]]
    scans = 1799
    sent = scans - failed - empty
    arrived = sent - lost
    say = {"n": n, "limit": limit, "size": size, "scans": scans, "sent": sent, "refused": 0,
           "arrived": arrived, "events": scans - lost, "reports": scans - lost, "crc": failed,
           "timeout": 0, "nak": 0, "age": -37 * n, "known": 500 - 37 * n, "longest": 2014,
           "gaps": f"{arrived - failed}/{failed}/0/0/0/0/0"}
    say.update(over)
    return ("[00:01:02.003,004] \x1b[0m<inf> link_test: WINDOW " +
            " ".join(f"{k}={v}" for k, v in say.items()) + "\x1b[0m")


def log_of(lines):
    log = link_test.Log()
    for line in lines:
        log.read(line)
    return log


def limit_of(n):
    return link_test.SETTINGS[ORDERS[n // 4 % 4][n % 4]][0]


class ReadsTheLog(unittest.TestCase):
    def test_a_window_accounts_for_every_scan(self):
        w = log_of([window_line(4, failed=30, empty=12)]).windows[0]
        self.assertEqual((w.skipped, w.lost, w.failed, w.empty), (42, 0, 30, 12))
        self.assertAlmostEqual(w.percent("arrived") + w.percent("skipped"), 100)
        self.assertIsNone(w.fault())

    def test_a_packet_lost_after_sending_is_not_a_skipped_scan(self):
        w = log_of([window_line(4, lost=5)]).windows[0]
        self.assertEqual((w.skipped, w.lost), (0, 5))

    def test_damage_on_the_way_to_the_peripheral_is_the_air_too(self):
        w = log_of([window_line(4, failed=10, crc=3, timeout=5, nak=2)]).windows[0]
        self.assertEqual((w.failed, w.empty), (10, 0))

    def test_a_line_cut_short_is_ignored(self):
        self.assertEqual(log_of([window_line(4)[:150], "link_test: CHANNELS 1/2,3/4"]).windows, [])

    def test_windows_that_measure_something_else_are_left_out(self):
        log = log_of([window_line(1, scans=400), window_line(2, events=180, reports=180),
                      window_line(3, reports=900), window_line(4)])
        self.assertEqual([w.n for w in log.usable()], [4])

    def test_the_mouse_belongs_to_the_window_before_it(self):
        log = log_of(["12:00:00 MOUSE 0.50", window_line(1), "12:00:02 MOUSE 0.75", window_line(2)])
        self.assertEqual([w.mouse for w in log.windows], [0.75, 0.0])

    def test_a_lost_link_and_its_interval_are_kept(self):
        log = log_of(["<inf> link_radio: Link up: interval 1000 us, PHY 2M, 35 bytes per packet",
                      "<wrn> link_radio: Lost the other half: reason 0x08",
                      "<inf> link_test: SIGNAL rssi=-41"])
        self.assertEqual((log.link_lost, log.interval_us, log.signal), (1, 0, [-41]))


class Compares(unittest.TestCase):
    def log(self, **by_limit):
        """Forty blocks whose air gets worse all the time, with empty events only at 2 in flight."""
        dice = random.Random(1)
        return log_of(window_line(n, failed=20 + n + dice.randrange(10),
                                  empty=36 if limit_of(n) == 2 else 0) for n in range(160))

    def test_a_drift_does_not_pass_for_an_effect(self):
        blocks = link_test.blocks_of(self.log().usable())
        _, high, low = link_test.COMPARISONS[0]
        mean, least, most = link_test.difference(blocks, lambda w: w.percent("failed"), high, low)
        self.assertLess(abs(mean), 0.1)
        self.assertLess(least, 0)
        self.assertGreater(most, 0)

    def test_what_2_in_flight_costs_is_found_through_the_drift(self):
        blocks = link_test.blocks_of(self.log().usable())
        _, high, low = link_test.COMPARISONS[0]
        mean, least, most = link_test.difference(blocks, lambda w: w.percent("empty"), high, low)
        self.assertAlmostEqual(mean, -2.0, delta=0.01)
        self.assertLess(most, 0)

    def test_a_block_with_a_window_missing_is_not_compared(self):
        log = log_of(window_line(n) for n in range(12) if n != 5)
        self.assertEqual(len(link_test.blocks_of(log.usable())), 2)

    def test_the_report_names_what_it_left_out(self):
        text = "\n".join(link_test.report(log_of([window_line(n) for n in range(8)] +
                                                 [window_line(8, scans=3)])))
        self.assertIn("8 usable windows in 2 whole blocks. 1 left out: packets stopped", text)

    def test_a_few_blocks_are_shown_and_not_compared(self):
        few, enough = (link_test.report(log_of(window_line(n) for n in range(4 * blocks)))
                       for blocks in (link_test.MIN_BLOCKS - 1, link_test.MIN_BLOCKS))
        self.assertIn(link_test.TOO_FEW, few)
        self.assertNotIn("Differences within a block", "\n".join(few))
        self.assertIn("Differences within a block", "\n".join(enough))

    def test_a_log_with_nothing_in_it_still_gives_a_report(self):
        self.assertIn(link_test.TOO_FEW, link_test.report(link_test.Log()))


class Board:
    """A board on USB, or a bootloader drive, as the script sees them."""

    def __init__(self, test, says):
        self.folder = tempfile.mkdtemp()
        self.addCleanup = test.addCleanup
        self.says = list(says)

    def readline(self):
        return (self.says.pop(0) + "\n").encode() if self.says else b""

    def __enter__(self):
        return self

    def __exit__(self, *_):
        return False


@contextlib.contextmanager
def at_the_desk(**patches):
    """No sound, no speech, no waiting, and what the script prints."""
    printed = io.StringIO()
    with mock.patch.multiple(link_test, sound=mock.DEFAULT, speak=mock.DEFAULT, **patches) as made, \
            mock.patch.object(link_test.time, "sleep"), contextlib.redirect_stdout(printed):
        yield printed, made


class RunsAtTheDesk(unittest.TestCase):
    def test_it_collects_until_the_goal_through_a_cable_that_comes_loose(self):
        import serial
        first = Board(self, [window_line(n) for n in range(3)])
        second = Board(self, [window_line(n) for n in range(4, 12)])

        def loose():
            if first.says:
                return Board.readline(first)
            raise serial.SerialException("gone")

        first.readline = loose
        boards = [first, second]
        raw = io.StringIO()
        with at_the_desk(port_of=lambda role: types.SimpleNamespace(device="x"),
                         open_port=lambda device: boards.pop(0)) as (printed, made):
            log = link_test.collect(raw, 10)
        self.assertEqual(len(log.windows), 10)
        self.assertEqual(raw.getvalue().count("WINDOW"), 10)
        self.assertEqual(raw.getvalue().count("MOUSE"), 10)
        self.assertEqual([c.args[0] for c in made["speak"].call_args_list],
                         ["The link test is half done."])
        self.assertIn("0:00 left", printed.getvalue())

    def test_the_saved_log_gives_the_same_report(self):
        raw = io.StringIO()
        board = Board(self, [window_line(n, failed=n) for n in range(16)])
        with at_the_desk(port_of=lambda role: types.SimpleNamespace(device="x"),
                         open_port=lambda device: board):
            log = link_test.collect(raw, 16)
        self.assertEqual(link_test.report(log_of(raw.getvalue().splitlines())), link_test.report(log))

    def flash(self, info, starts):
        """Flashes one board whose drive says info and which starts the test as starts says."""
        with tempfile.TemporaryDirectory() as folder:
            volume = os.path.join(folder, "NICENANO")
            image = os.path.join(folder, "image.uf2")
            os.mkdir(volume)
            for path, text in ((os.path.join(volume, "INFO_UF2.TXT"), info), (image, "the image")):
                with open(path, "w", encoding="utf8") as out:
                    out.write(text)
            role = link_test.Role("peripheral", "first", (1, 2), image)
            with at_the_desk(VOLUMES=volume, until=lambda ready, seconds: None,
                             runs_the_test=mock.Mock(side_effect=starts)) as (_, made):
                link_test.flash(role)
            with open(os.path.join(volume, "zephyr.uf2"), encoding="utf8") as written:
                self.assertEqual(written.read(), "the image")
            return made

    def test_a_board_that_did_not_start_is_flashed_again(self):
        made = self.flash("UF2 Bootloader 0.6.0\nSoftDevice: S140 6.1.1\n", [False, True])
        self.assertEqual([c.args for c in made["sound"].call_args_list][-1], ("Glass",))

    def test_a_bootloader_of_another_kind_is_not_written_to(self):
        with self.assertRaises(SystemExit):
            self.flash("UF2 Bootloader 0.9.2\nSoftDevice: S140 7.3.0\n", [True])


if __name__ == "__main__":
    unittest.main()
