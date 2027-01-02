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


def window_line(n, scans=1799, failed=0, empty=0, lost=0, **over):
    """What the central logs for window n, with the faults given in events and packets."""
    limit, size = link_test.SETTINGS[ORDERS[n // 4 % 4][n % 4]]
    sent = scans - failed - empty
    arrived = sent - lost
    say = {"n": n, "limit": limit, "size": size, "scans": scans, "sent": sent, "refused": 0,
           "arrived": arrived, "events": scans - lost, "reports": scans - lost, "crc": failed,
           "timeout": 0, "nak": 0, "age": -37 * n, "known": 500 - 37 * n, "longest": 2014,
           "gaps": f"{arrived - failed}/{failed}/0/0/0/0/0"}
    say.update(over)
    numbers = [int(v) for text in say.values() for v in str(text).split("/")]
    say["sum"] = sum(numbers) % 2**32
    return ("[00:01:02.003,004] \x1b[0m<inf> link_test: WINDOW " +
            " ".join(f"{k}={v}" for k, v in say.items()) + "\x1b[0m")


def log_of(lines):
    log = link_test.Log()
    for line in lines:
        log.read(line)
    return log


def limit_of(n):
    return link_test.SETTINGS[ORDERS[n // 4 % 4][n % 4]][0]


OPENED = f"12:00:00 {link_test.CONSOLE_OPENED}"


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
        channels = "link_test: CHANNELS " + ",".join(["1/40"] * 37)
        whole = log_of([window_line(n) for n in range(16)] + [channels, "link_test: SIGNAL rssi=-41"])
        self.assertEqual((len(whole.windows), len(whole.channels), whole.signal), (16, 1, [-41]))
        cut = log_of([plain[:i] for plain in (link_test.plain(window_line(4)), channels)
                      for i in range(len(plain) - 3)] + ["link_test: SIGNAL rssi="])
        self.assertEqual((cut.windows, cut.channels, cut.signal), ([], [], []))

    def test_an_event_without_a_report_is_not_called_empty(self):
        w = log_of([window_line(4, failed=3, reports=1792)]).windows[0]
        self.assertEqual((w.unreported, w.failed, w.empty), (7, 3, 0))
        self.assertIsNotNone(log_of([window_line(4, reports=1780)]).windows[0].fault())

    def test_a_report_on_the_other_side_of_its_packet_loses_no_window(self):
        log = log_of([window_line(n, events=1799 - n % 3, reports=1799 - n % 3) for n in range(4, 24)])
        self.assertEqual(len(log.usable()), 20)
        self.assertNotIn("-0.", "\n".join(link_test.report(log)))

    def test_every_scan_is_in_one_column(self):
        w = log_of([window_line(4, failed=9, empty=20, lost=2, refused=4, arrived=1764,
                                gaps="1755/9/0/0/0/0/0")]).windows[0]
        self.assertEqual(w.arrived + w.skipped + w.refused + w.lost, w.scans)
        self.assertEqual((w.skipped, w.refused, w.lost), (29, 4, 2))

    def test_windows_that_measure_something_else_are_left_out(self):
        log = log_of([window_line(1, scans=400), window_line(2, events=180, reports=180),
                      window_line(3, reports=900), window_line(4)])
        self.assertEqual([w.n for w in log.usable()], [4])

    def test_a_line_with_a_digit_missing_is_ignored(self):
        line = link_test.plain(window_line(4, failed=30))
        start = line.index("n=")
        for i in range(start, len(line)):
            if line[i].isdigit() and line[i] != "0":
                self.assertEqual(log_of([line[:i] + line[i + 1:]]).windows, [], i)
                self.assertEqual(log_of([line[:i] + "0" + line[i + 1:]]).windows, [], i)

    def test_a_lost_link_and_the_signal_are_kept(self):
        log = log_of(["<inf> link_radio: Link up: interval 1000 us, PHY 2M, 35 bytes per packet",
                      "<wrn> link_radio: Lost the other half: reason 0x08",
                      "<inf> link_test: SIGNAL rssi=-41"])
        self.assertEqual((log.link_lost, log.signal), (1, [-41]))


class LeavesOutTheBacklog(unittest.TestCase):
    """What a board still had to say when the console was opened can be from another placement."""

    CHANNELS = "link_test: CHANNELS " + ",".join(["1/40"] * 37)

    def test_a_jump_later_in_the_run_drops_nothing(self):
        """A warning can hold up the reading, and the lines after it then come at once."""
        log = log_of([OPENED] + self.came(*self.live(4, 30), (30, 60), (32, 60), (33, 60)))
        self.assertEqual((len(log.windows), log.backlog), (29, 0))

    def came(self, *windows):
        """Lines of a log: each window by its number and the second in which its line came."""
        return [f"12:{s // 60:02d}:{s % 60:02d} {link_test.plain(window_line(n))}" for n, s in windows]

    def live(self, start, stop, at=0):
        return [(n, at + 2 * (n - start)) for n in range(start, stop)]

    def test_windows_before_the_jump_do_not_count(self):
        log = log_of([OPENED, "link_test: SIGNAL rssi=-30"] +
                     self.came((320, 5), (321, 5), (401, 6), (402, 8)) + ["link_test: SIGNAL rssi=-50"])
        self.assertEqual([w.n for w in log.windows], [401, 402])
        self.assertEqual((log.backlog, log.signal), (2, [-50]))

    def test_a_signal_kept_without_a_window_does_not_count(self):
        log = log_of([OPENED, "link_test: SIGNAL rssi=-30"] +
                     self.came((401, 6)) + ["link_test: SIGNAL rssi=-50"])
        self.assertEqual(log.signal, [-50])

    def test_a_line_lost_at_any_point_of_a_run_drops_no_other(self):
        for lost in range(4, 40):
            for lines in (1, 3):
                gone = range(lost, lost + lines)
                log = log_of([OPENED] +
                             self.came(*(w for w in self.live(4, 44) if w[0] not in gone)))
                self.assertEqual((len(log.windows), log.backlog), (40 - lines, 0), gone)

    def test_a_line_lost_right_after_the_backlog_drops_no_live_one(self):
        log = log_of([OPENED] + self.came((16, 2), (19, 2), (20, 4), (21, 6), (23, 10)))
        self.assertEqual([w.n for w in log.windows], [19, 20, 21, 23])

    def test_only_the_lines_since_the_console_was_opened_again_are_dropped(self):
        log = log_of([OPENED] + self.came(*self.live(4, 16)) +
                     [OPENED.replace("00:00", "00:49")] + self.came((16, 50), (17, 50), (30, 52), (31, 54)))
        self.assertEqual([w.n for w in log.windows], [*range(4, 16), 30, 31])

    def test_midnight_is_no_jump(self):
        lines = ["23:59:58 " + link_test.plain(window_line(4)), "00:00:00 " + link_test.plain(window_line(5))]
        opened = OPENED.replace("12:00:00", "23:59:57")
        self.assertEqual(len(log_of([opened] + lines).windows), 2)

    def test_channels_that_cover_windows_from_before_do_not_count(self):
        log = log_of([OPENED] + self.came(*self.live(25, 32)) + [self.CHANNELS] +
                     self.came(*self.live(32, 48, at=14)) + [self.CHANNELS])
        self.assertEqual(len(log.channels), 1)


class Compares(unittest.TestCase):
    def log(self):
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

    def test_windows_of_two_connections_share_no_block(self):
        again = [window_line(n) for n in range(1, 13)]
        blocks = link_test.blocks_of(log_of(again + again).usable())
        self.assertEqual(len(blocks), 4)
        apart = log_of([window_line(4), window_line(5), "link_radio: Lost the other half: reason 0x08",
                        window_line(6), window_line(7)])
        self.assertEqual(link_test.blocks_of(apart.usable()), [])
        for words in ("link_radio: Link up: interval 1000 us", "link_radio: Test of the link: the packets",
                      link_test.CONSOLE_OPENED):
            apart = log_of([window_line(4), window_line(5), window_line(6), words, window_line(7)])
            self.assertEqual(link_test.blocks_of(apart.usable()), [], words)

    def test_the_first_comparison_is_the_one_of_the_keyboard(self):
        _, high, low = link_test.COMPARISONS[0]
        self.assertEqual((high, low), (((3, 28),), ((2, 28),)))

    def test_a_block_with_a_window_missing_is_not_compared(self):
        log = log_of(window_line(n) for n in range(12) if n != 5)
        self.assertEqual(len(link_test.blocks_of(log.usable())), 2)

    def test_the_report_names_what_it_left_out(self):
        text = "\n".join(link_test.report(log_of([window_line(n) for n in range(8)] +
                                                 [window_line(8, scans=3)])))
        self.assertIn("8 usable windows, 8 of them in 2 whole blocks. 1 left out: packets stopped", text)

    def test_the_rule_wants_a_difference_that_matters(self):
        def rule(extra_us):
            log = log_of(window_line(n, known=500 - 37 * n + n % 7 + (extra_us if limit_of(n) == 3 else 0))
                         for n in range(80))
            return link_test.verdict(link_test.blocks_of(log.usable()))
        self.assertIn("2 in flight, because with 3 the newest scan is 1.0", rule(1000))
        self.assertIn("3 in flight, because the newest scan is 0.2", rule(-250))
        self.assertIn("do not differ enough", rule(-60))
        self.assertIn("do not differ enough", rule(60))

    def test_a_difference_that_may_be_smaller_than_it_looks_does_not_decide(self):
        """As two limits that sent every scan alike came out in review: -0.11 ms, -0.19 to -0.04."""
        with mock.patch.object(link_test, "difference", return_value=(-0.11, -0.19, -0.04)):
            self.assertIn("do not differ enough", link_test.verdict([]))

    def test_a_few_blocks_are_shown_and_not_compared(self):
        few, enough = (link_test.report(log_of(window_line(n) for n in range(4 * blocks)))
                       for blocks in (link_test.MIN_BLOCKS - 1, link_test.MIN_BLOCKS))
        self.assertIn(link_test.TOO_FEW, few)
        self.assertNotIn("Differences within a block", "\n".join(few))
        self.assertIn("Differences within a block", "\n".join(enough))

    def test_a_log_with_nothing_in_it_still_gives_a_report(self):
        self.assertIn(link_test.TOO_FEW, link_test.report(link_test.Log()))


class Clock:
    """Time at the desk. It passes while the script waits, listens, and speaks."""

    def __init__(self):
        self.now = 1000.0

    def pass_s(self, seconds):
        self.now += seconds

    def time_of_day(self):
        s = int(self.now)
        return f"{s // 3600 % 24:02d}:{s // 60 % 60:02d}:{s % 60:02d}"


class Board:
    """
    The console of a board that logs these lines, a window every 2 s. Lines that came while nobody
    read are there at once. None is a window of which the line never comes.
    """

    def __init__(self, says, clock=None):
        self.says = list(says)
        self.loose = False
        self.clock = clock or Clock()
        self.next_s = self.clock.now

    def comes_loose(self):
        """The cable comes out after the last line."""
        self.loose = True

    def readline(self):
        if self.says and self.next_s > self.clock.now + 0.1:
            self.clock.pass_s(0.1)
            return b""
        if self.says:
            self.clock.now = max(self.clock.now, self.next_s)
            line = self.says.pop(0)
            if line is None or "WINDOW" in line:
                self.next_s += 2
            return b"" if line is None else (line + "\n").encode()
        self.clock.pass_s(0.1)
        if self.loose:
            import serial
            raise serial.SerialException("gone")
        return b""

    def __enter__(self):
        return self

    def __exit__(self, *_):
        return False


@contextlib.contextmanager
def at_the_desk(clock=None, **patches):
    """No sound, and the clock of the desk instead of the real one. Speaking takes 7 s."""
    clock = clock or Clock()
    printed = io.StringIO()
    with mock.patch.multiple(link_test, sound=mock.DEFAULT, speak=mock.DEFAULT,
                             time_of_day=clock.time_of_day, **patches) as made, \
            mock.patch.object(link_test.time, "sleep", clock.pass_s), \
            mock.patch.object(link_test.time, "monotonic", lambda: clock.now), \
            contextlib.redirect_stdout(printed):
        made["speak"].side_effect = lambda words: clock.pass_s(7)
        yield printed, made


class RunsAtTheDesk(unittest.TestCase):
    def collect(self, goal, *boards):
        """Runs the collection on consoles that give these lines, one console after the other."""
        clock, raw = Clock(), io.StringIO()
        boards = [Board(lines, clock) for lines in boards]
        for board in boards[:-1]:
            board.comes_loose()

        def open_port(device):
            boards[0].next_s = clock.now
            return boards.pop(0)

        with at_the_desk(clock, port_of=lambda role: types.SimpleNamespace(device="x") if boards else None,
                         open_port=open_port) as (printed, made):
            log, finished = link_test.collect(raw, goal)
        self.took_s = clock.now - 1000
        return log, finished, [c.args[0] for c in made["speak"].call_args_list], raw, printed

    def test_it_collects_until_the_goal_through_a_cable_that_comes_loose(self):
        log, finished, said, raw, printed = self.collect(
            4, [window_line(n) for n in range(6)], [window_line(n) for n in range(7, 30)])
        self.assertTrue(finished)
        self.assertEqual(len(link_test.blocks_of(log.usable())), 4)
        self.assertEqual(raw.getvalue().count("WINDOW"), len(log.windows))
        self.assertEqual(said, ["The link test is half done."])
        self.assertIn("0:00 left", printed.getvalue())

    def test_the_saved_log_gives_the_same_report(self):
        log, _, _, raw, _ = self.collect(3, [window_line(n, failed=n) for n in range(16)])
        self.assertEqual(link_test.report(log_of(raw.getvalue().splitlines())), link_test.report(log))

    def test_windows_that_measure_nothing_are_said_aloud_and_end_the_test(self):
        log, finished, said, *_ = self.collect(
            100, [window_line(n, events=180, reports=180, arrived=180, sent=180,
                              gaps="0/0/0/0/180/0/0") for n in range(300)])
        self.assertFalse(finished)
        self.assertEqual(log.usable(), [])
        self.assert_gave_up_on_time()
        self.assertEqual(len(said), 5)
        self.assertIn("because the connection interval was not 1 ms", said[0])

    def assert_gave_up_on_time(self, blocks_took_s=0):
        """Three minutes after the last whole block, and up to one spoken sentence."""
        self.assertGreater(self.took_s, 180 + blocks_took_s)
        self.assertLess(self.took_s, 190 + blocks_took_s)

    def test_a_controller_that_reports_nothing_ends_the_test(self):
        log, finished, said, *_ = self.collect(
            75, [window_line(n, events=0, reports=0) for n in range(200)])
        self.assertFalse(finished)
        self.assert_gave_up_on_time()
        self.assertIn("because the controller left out reports", said[0])

    def test_lines_that_all_come_damaged_end_the_test(self):
        log, finished, said, *_ = self.collect(75, [window_line(n)[:-6] for n in range(200)])
        self.assertFalse(finished)
        self.assert_gave_up_on_time()
        self.assertEqual(log.windows, [])
        self.assertIn("because its lines come damaged", said[0])

    def test_usable_windows_that_never_make_a_block_are_not_progress(self):
        log, finished, said, *_ = self.collect(
            75, [window_line(n, reports=1799 if n % 4 else 1700) for n in range(400)])
        self.assertFalse(finished)
        self.assert_gave_up_on_time()
        self.assertIn("because the controller left out reports", said[0])

    def test_a_board_that_says_nothing_ends_the_test_after_three_minutes(self):
        _, finished, said, *_ = self.collect(75, [])
        self.assertFalse(finished)
        self.assert_gave_up_on_time()
        self.assertIn("do not hear each other", said[0])

    def test_a_window_now_and_then_does_not_hold_up_the_end(self):
        _, finished, said, *_ = self.collect(
            75, [window_line(n) if n % 12 == 0 else None for n in range(600)])
        self.assertFalse(finished)
        self.assert_gave_up_on_time()

    def test_a_cable_left_out_ends_the_test_with_what_there_is(self):
        log, finished, said, *_ = self.collect(75, [window_line(n) for n in range(40)], [])
        self.assertFalse(finished)
        self.assertEqual(len(link_test.blocks_of(log.usable())), 10)
        self.assert_gave_up_on_time(blocks_took_s=78)

    def test_speaking_while_windows_come_loses_none_of_them(self):
        """As in review: four lines cut short, and a warning that holds up the reading for 7 s."""
        cut = (39, 43, 47, 49)
        log, finished, said, *_ = self.collect(
            12, [window_line(n)[:80] if n in cut else window_line(n) for n in range(20, 90)])
        self.assertTrue(finished)
        self.assertEqual(len(said), 2)
        self.assertEqual(log.backlog, 0)
        self.assertEqual([w.n for w in log.windows], [n for n in range(20, log.windows[-1].n + 1) if n not in cut])

    def test_an_early_stop_does_not_sound_like_the_end(self):
        args = types.SimpleNamespace(no_flash=True, minutes=10)
        for finished, last in ((True, ("Glass", 3)), (False, ("Sosumi", 2))):
            with tempfile.TemporaryDirectory() as args.out, \
                    at_the_desk(collect=lambda raw, goal, f=finished: (link_test.Log(), f)) as (_, made):
                with contextlib.nullcontext() if finished else self.assertRaises(SystemExit):
                    link_test.cmd_run(args)
            self.assertEqual(made["sound"].call_args_list[-1].args, last)
            self.assertEqual("finished" in made["speak"].call_args_list[-1].args[0], finished)

    def test_a_line_that_comes_in_pieces_is_read_whole(self):
        console = types.SimpleNamespace(readline=iter([b"link_test: SIG", b"", b"NAL rssi=-41\r\n"]).__next__)
        lines = link_test.lines_of(console)
        self.assertEqual([next(lines) for _ in range(3)], [None, None, "link_test: SIGNAL rssi=-41"])

    def flashes(self, *boards, others=()):
        """Runs flash_both() while the person takes these boards in turn. others are on USB anyway."""
        on_usb, given, asked, boards = dict(others), [], [], list(boards)

        def flash(role, ask=None):
            asked.append(ask)
            number = boards.pop(0)
            on_usb[number] = role.name
            given.append((role.name, number))
            return number

        with at_the_desk(flash=flash, port_of=lambda role, number=None: any(
                name == role.name and number in (None, n) for n, name in on_usb.items())):
            link_test.flash_both()
        return given, asked

    def test_two_boards_are_flashed_once_each(self):
        self.assertEqual(self.flashes("A", "B"), ([("peripheral", "A"), ("central", "B")], [None, None]))

    def test_both_images_on_one_board_are_noticed_while_the_other_holds_an_old_one(self):
        old = [("B", "peripheral")]
        given, said = self.flashes("A", "A", "B", others=old)
        self.assertEqual(given[2:], [("peripheral", "B")])
        self.assertIn("same board", said[2])
        given, said = self.flashes("A", "A", "A", "B", "A", others=old)
        self.assertEqual(given[3:], [("peripheral", "B"), ("central", "A")])
        self.assertIn("same board", said[3])
        self.assertIn("The second board is gone", said[4])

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
        for says in ("UF2 Bootloader 0.6.0\nSoftDevice: S140 version 6.1.1\n",
                     "UF2 Bootloader 0.9.2\nSoftDevice: S140 6.1.1\n"):
            made = self.flash(says, [False, True])
            self.assertEqual([c.args for c in made["sound"].call_args_list][-1], ("Glass",))

    def test_a_bootloader_of_another_kind_is_not_written_to(self):
        with self.assertRaises(SystemExit):
            self.flash("UF2 Bootloader 0.9.2\nSoftDevice: S140 7.3.0\n", [True])


if __name__ == "__main__":
    unittest.main()
