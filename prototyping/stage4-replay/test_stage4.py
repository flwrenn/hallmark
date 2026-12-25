"""Made-up recordings with known answers for stage4.py. No hardware.

    python3 -m unittest discover -s prototyping/stage4-replay

Each recording goes through Stage 1's or Stage 2's own capture code, so a change to their CSV
fails here. The depths are what a finger does, in mm, and every expected value follows from them.
"""

import argparse
import contextlib
import csv
import io
import os
import random
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
for stage in ("stage1-adc", "stage2-mux"):
    sys.path.insert(0, os.path.join(os.path.dirname(HERE), stage))
sys.path.insert(0, HERE)
import test_stage1  # noqa: E402
import test_stage2  # noqa: E402
import stage4  # noqa: E402
from test_stage1 import stage1  # noqa: E402
from test_stage2 import stage2  # noqa: E402

CPM = 147
REST = 1900
SENTENCE = "thecatsat"
SIX_KEYS = "thecas"

HANDS_OFF = [(0, 1000)]
TAP = [(3.4, 10), (3.4, 10), (0, 10), (0, 20)]
LETTER = [(1.1, 10), (1.1, 20), (0, 10), (0, 10)]


def setUpModule():
    """Compiles the replay program once. CommandLine runs the script with its own compile."""
    scratch = tempfile.TemporaryDirectory()
    unittest.addModuleCleanup(scratch.cleanup)
    once = mock.patch("stage4.compile_replay", return_value=stage4.compile_replay(scratch.name))
    once.start()
    unittest.addModuleCleanup(once.stop)


def finger(*moves):
    """Depth in mm for each ms: a ramp from the last depth to each (mm, ms) in turn."""
    depth, trace = 0, []
    for mm, ms in moves:
        trace += [depth + (mm - depth) * (i + 1) / ms for i in range(ms)]
        depth = mm
    return trace


def ripple(mm, ms, swing):
    """A held key that moves up and down by swing around mm, in steps of 10 ms."""
    return [(mm + (swing / 2 if i % 2 else -swing / 2), 10) for i in range(ms // 10)]


def counts(trace, sigma=0.0, sign=1, cpm=CPM):
    rng = random.Random(1)
    return [round(REST + sign * mm * cpm + rng.gauss(0, sigma)) for mm in trace]


class Stage4(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.scratch = scratch.name

    def capture(self, module, board, info):
        args = argparse.Namespace(yes=True, out=tempfile.mkdtemp(dir=self.scratch))
        with contextlib.redirect_stdout(io.StringIO()):
            module.capture_stream(board, info, args, "taps", 1, "")
        (name,) = os.listdir(args.out)
        return os.path.join(args.out, name)

    def one_key(self, raw, **board):
        """A Stage 1 recording."""
        return self.capture(stage1, test_stage1.FakeBoard(raw, **board), {"app": "stage1-adc"})

    def six_keys(self, columns, **board):
        """A Stage 2 recording of one column of readings for each channel."""
        frames = [(60_000, 30_000, list(raw)) for raw in zip(*columns)]
        return self.capture(stage2, test_stage2.FakeBoard(frames, **board), test_stage2.INFO)

    def sentences(self, times, letter, first=None, **reading):
        """Six keys on which "the cat sat" is typed, each key pressed as letter, except that the
        first one is pressed as first."""
        presses = [first or letter] + [letter] * (len(SENTENCE) * times - 1)
        columns = []
        for key in SIX_KEYS:
            moves = list(HANDS_OFF)
            for typed, press in zip(SENTENCE * times, presses):
                moves += press if typed == key else [(0, sum(ms for _, ms in press))]
            columns.append(counts(finger(*moves), **reading))
        return self.six_keys(columns)

    def score(self, command, *argv, cpm=CPM):
        self.printed = io.StringIO()
        with contextlib.redirect_stdout(self.printed):
            rows = stage4.score([command, "--counts-per-mm", str(cpm), *map(str, argv)])
        return {r.metric: r for r in rows}

    def taps(self, count, *recordings, **options):
        return self.score("taps", "--count", count, *recordings, **options)

    def assertRow(self, row, result, measured):
        self.assertEqual(row.result, result, row.measured)
        self.assertRegex(row.measured, measured)


class RapidTrigger(Stage4):
    def test_a_thousand_clean_taps_pass(self):
        rows = self.taps(1000, self.one_key(counts(finger(*HANDS_OFF, *TAP * 1000), sigma=2)))
        for mm in (0.1, 0.2, 0.5):
            self.assertRow(rows[f"RT false triggers at {mm} mm"], "PASS", "^0 in 1000 taps$")
            self.assertRow(rows[f"RT missed actuations at {mm} mm"], "-", "^0 of 1000 taps$")
        self.assertRow(rows["RT min sensitivity"], "PASS", "0.1 mm had .* in 1000 taps$")

    def test_recordings_add_up_to_the_thousand_taps_a_pass_needs(self):
        fifty = [self.one_key(counts(finger(*HANDS_OFF, *TAP * 50), sigma=2)) for _ in range(20)]
        self.assertRow(self.taps(50, *fifty)["RT false triggers at 0.2 mm"], "PASS",
                       "^0 in 1000 taps$")
        rows = self.taps(50, *fifty[:19])
        self.assertRow(rows["RT false triggers at 0.2 mm"], "inconclusive", "^0 in 950 taps, and")
        self.assertRow(rows["RT min sensitivity"], "inconclusive", "in 950 taps, and")

    def test_noise_at_rest_triggers_nothing(self):
        slow = [(3.4, 15), (0, 15), (0, 5000)]
        rows = self.taps(5, self.one_key(counts(finger(*HANDS_OFF, *slow * 5), sigma=6)))
        self.assertRow(rows["RT false triggers at 0.1 mm"], "inconclusive", "^0 in 5 taps")

    def test_noise_on_a_half_lifted_key_triggers_nothing(self):
        lingering = [(3.4, 10), (1.5, 10), (1.5, 200), (0, 10), (0, 20)]
        rows = self.taps(20, self.one_key(counts(finger(*HANDS_OFF, *lingering * 20), sigma=1)))
        self.assertRow(rows["RT false triggers at 0.1 mm"], "inconclusive", "^0 in 20 taps")

    def test_noise_past_a_sensitivity_fails_it_and_raises_the_minimum(self):
        shaky = [(3.0, 10), *ripple(3.0, 40, swing=0.15), (0, 10), (0, 20)]
        rows = self.taps(1000, self.one_key(counts(finger(*HANDS_OFF, *shaky * 1000))))
        self.assertEqual(rows["RT false triggers at 0.1 mm"].result, "FAIL")
        self.assertRow(rows["RT false triggers at 0.2 mm"], "PASS", "^0 in 1000 taps$")
        self.assertRow(rows["RT min sensitivity"], "PASS", "0.2 mm had no false trigger")

    def test_the_minimum_is_no_finer_than_three_sigma_at_rest(self):
        noisy_rest = counts(finger(*HANDS_OFF), sigma=8)
        rows = self.taps(1000, self.one_key(noisy_rest + counts(finger(*TAP * 1000))))
        self.assertRow(rows["RT false triggers at 0.1 mm"], "PASS", "^0 in 1000 taps$")
        self.assertRow(rows["RT min sensitivity"], "PASS", "0.16. mm had no false trigger")

    def test_a_calculated_minimum_just_under_a_line_is_graded_unrounded(self):
        """3 sigma is 30.0 counts, or 0.196 mm. One more count would be 0.203 mm."""
        rest = [REST + 10, REST - 10] * 500
        rows = self.taps(1000, self.one_key(rest + counts(finger(*TAP * 1000), cpm=153)), cpm=153)
        self.assertRow(rows["RT min sensitivity"], "PASS", "0.196 mm had no false trigger")

    def test_noise_past_every_sensitivity_fails_every_row(self):
        shaky = [(3.0, 15), *ripple(2.7, 40, swing=0.6), (0, 15), (0, 30)]
        rows = self.taps(50, self.one_key(counts(finger(*HANDS_OFF, *shaky * 50))))
        for metric in ("RT min sensitivity", "RT false triggers at 0.1 mm",
                       "RT false triggers at 0.2 mm", "RT false triggers at 0.5 mm"):
            self.assertEqual(rows[metric].result, "FAIL", metric)

    def test_a_minimum_between_the_lines_reads_between(self):
        shaky = [(3.0, 10), *ripple(3.0, 40, swing=0.3), (0, 10), (0, 20)]
        rows = self.taps(1000, self.one_key(counts(finger(*HANDS_OFF, *shaky * 1000))))
        self.assertRow(rows["RT min sensitivity"], "between", "0.5 mm had no false trigger")

    def test_partial_releases_are_missed_by_a_coarse_sensitivity_and_grade_nothing(self):
        flutter = [(3.4, 10), *[(3.1, 10), (3.4, 10)] * 999, (0, 10), (0, 100)]
        rows = self.taps(1000, self.one_key(counts(finger(*HANDS_OFF, *flutter), sigma=1)))
        self.assertRow(rows["RT missed actuations at 0.2 mm"], "-", "^0 of 1000 taps$")
        self.assertRow(rows["RT missed actuations at 0.5 mm"], "-", "^999 of 1000 taps$")
        self.assertRow(rows["RT false triggers at 0.2 mm"], "inconclusive", "^0 in 1000 taps$")
        self.assertIn("a wobble looks the same", self.printed.getvalue())

    def test_a_false_trigger_and_a_missed_tap_do_not_cancel_out(self):
        bounce = [(3.4, 15), (3.1, 10), (3.4, 10), (0, 15), (0, 50)]
        shallow = [(0.8, 15), (0, 15), (0, 50)]
        rows = self.taps(3, self.one_key(counts(finger(*HANDS_OFF, *TAP, *bounce, *shallow))))
        self.assertRow(rows["RT false triggers at 0.2 mm"], "inconclusive", "^1 in 2 taps")
        self.assertRow(rows["RT missed actuations at 0.2 mm"], "-",
                       "^1 of 3 taps, 1 never reached the actuation point$")

    def test_another_movement_does_not_stand_in_for_a_tap(self):
        def tap_with_dip(mm):
            return [(3.4, 10), (mm, 10), (3.4, 10), (0, 10), (0, 20)]

        two_taps_hardly_apart, shallow_tap = tap_with_dip(3.1), [(0.8, 10), (0, 10), (0, 20)]
        brush, too_shallow = [(0.5, 10), (0, 10), (0, 20)], [(0.25, 10), (0, 10), (0, 20)]
        for lost, stand_in, clean in ((two_taps_hardly_apart, tap_with_dip(2.8), 997),
                                      (shallow_tap, tap_with_dip(1.6), 998),
                                      (too_shallow, tap_with_dip(1.0), 998),
                                      (two_taps_hardly_apart, brush, 998)):
            rows = self.taps(1000, self.one_key(counts(finger(*HANDS_OFF, *TAP * clean, *lost,
                                                              *stand_in))))
            self.assertEqual(rows["RT false triggers at 0.5 mm"].result, "inconclusive")
            self.assertIn("Record it again", self.printed.getvalue())

    def test_a_brush_that_leaves_the_key_near_rest_is_not_a_tap(self):
        rows = self.taps(1000, self.one_key(counts(finger(*HANDS_OFF, *TAP * 1000, (0.2, 20),
                                                          (0, 20)))))
        self.assertRow(rows["RT false triggers at 0.2 mm"], "PASS", "^0 in 1000 taps$")

    def test_one_false_trigger_in_a_short_recording_does_not_fail_the_minimum(self):
        wobble = [(3.4, 10), (2.8, 10), (3.4, 10), (0, 10), (0, 20)]
        rows = self.taps(50, self.one_key(counts(finger(*HANDS_OFF, *TAP * 49, *wobble))))
        self.assertRow(rows["RT false triggers at 0.5 mm"], "inconclusive", "^1 in 50 taps")
        self.assertRow(rows["RT min sensitivity"], "inconclusive", "at every setting")

    def test_a_calculated_minimum_past_the_fail_line_fails_in_a_short_recording(self):
        wobble = [(3.4, 10), (2.2, 10), (3.4, 10), (0, 10), (0, 20)]
        noisy_rest = counts(finger(*HANDS_OFF), sigma=30)
        for last in (TAP, wobble):
            rows = self.taps(50, self.one_key(noisy_rest + counts(finger(*TAP * 49, *last))))
            self.assertEqual(rows["RT min sensitivity"].result, "FAIL")

    def test_a_wrong_count_is_not_graded(self):
        recording = self.one_key(counts(finger(*HANDS_OFF, *TAP * 1000), sigma=2))
        for wrong in (999, 1001):
            rows = self.taps(wrong, recording)
            self.assertEqual(rows["RT false triggers at 0.2 mm"].result, "inconclusive")
            self.assertEqual(rows["RT min sensitivity"].result, "inconclusive")
            self.assertIn(f"{wrong} strokes were declared", self.printed.getvalue())

    def test_a_sensor_whose_output_falls_on_press_is_scored_the_same(self):
        trace = finger(*HANDS_OFF, *TAP * 50)
        rows = [self.taps(50, self.one_key(counts(trace, sign=sign))) for sign in (1, -1)]
        self.assertEqual(*rows)

    def test_the_measured_counts_per_mm_scales_every_depth(self):
        light = [(1.1, 15), (0, 15), (0, 50)]
        for cpm in (100, 147, 250):
            recording = self.one_key(counts(finger(*HANDS_OFF, *light * 50), cpm=cpm))
            rows = self.taps(50, recording, cpm=cpm)
            self.assertRow(rows["RT missed actuations at 0.2 mm"], "-", "^0 of 50 taps$")
            rows = self.taps(50, recording, cpm=cpm * 1.2)
            self.assertRow(rows["RT missed actuations at 0.2 mm"], "-", "^50 of 50 taps, 50 never")


class Timeline(Stage4):
    """Every case here passes when its recording is whole."""

    def grade(self, moves=HANDS_OFF, **board):
        raw = counts(finger(*moves, *TAP * 1000), sigma=2)
        return self.taps(1000, self.one_key(raw, **board))["RT false triggers at 0.2 mm"].result

    def test_a_dropped_sample_is_not_graded(self):
        self.assertEqual(self.grade(drop={5000}), "inconclusive")
        self.assertIn("1 dropped", self.printed.getvalue())

    def test_a_late_sample_is_not_graded(self):
        self.assertEqual(self.grade(late=1), "inconclusive")

    def test_a_hand_on_the_key_in_the_first_second_is_not_graded(self):
        self.assertEqual(self.grade(moves=[(0, 500), (0.5, 100), (0.5, 400), (0, 100)]),
                         "inconclusive")
        self.assertIn("hands-off second", self.printed.getvalue())

    def test_a_recording_that_ends_with_the_key_down_is_not_graded(self):
        raw = counts(finger(*HANDS_OFF, *TAP * 999, *TAP[:2]))
        self.assertEqual(self.taps(1000, self.one_key(raw))["RT false triggers at 0.2 mm"].result,
                         "inconclusive")
        self.assertIn("still down", self.printed.getvalue())

    def test_a_recording_that_does_not_count_its_late_samples_is_not_graded(self):
        path = self.one_key(counts(finger(*HANDS_OFF, *TAP * 1000), sigma=2))
        with open(path) as f:
            old = f.read().replace("'late': '0', ", "")
        with open(path, "w") as f:
            f.write(old)
        self.assertEqual(self.taps(1000, path)["RT false triggers at 0.2 mm"].result,
                         "inconclusive")

    def test_one_bad_recording_leaves_the_whole_run_ungraded(self):
        raw = counts(finger(*HANDS_OFF, *TAP * 1000), sigma=2)
        rows = self.taps(1000, self.one_key(raw), self.one_key(raw, late=1))
        self.assertEqual(rows["RT false triggers at 0.2 mm"].result, "inconclusive")


class Typing(Stage4):
    FIRMWARE = "HRM false activations, firmware rule"
    TIME = "HRM false activations, time-only 150 ms"

    def typed(self, times, letter, *argv, **reading):
        return self.score("typing", "--keys", SIX_KEYS, "--times", times, *argv,
                          self.sentences(times, letter, **reading))

    def test_quick_letters_are_no_modifier_at_any_depth_and_still_no_pass(self):
        """The replay cannot see a modifier that a second key decides."""
        for letter in (LETTER, TAP):
            rows = self.typed(100, letter, sigma=2)
            self.assertRow(rows[self.FIRMWARE], "inconclusive",
                           '^0 in 700 home row keystrokes of "the cat sat" by time alone')
            self.assertRow(rows[self.TIME], "-", "^0 in 700 ")

    def test_a_letter_that_turns_the_modifier_on_twice_counts_twice(self):
        twice = [(1.4, 10), (1.4, 200), (0.97, 10), (1.4, 10), (1.4, 200), (0, 10), (0, 10)]
        rows = self.typed(100, LETTER, first=twice)
        self.assertRow(rows[self.FIRMWARE], "inconclusive", "^2 in 700 ")

    def test_lingering_letters_count_but_do_not_fail(self):
        """In the firmware, a letter of the same hand would have made them letters."""
        def lingering(ms):
            return [(1.1, 5), (1.1, ms), (0, 5), (0, 5)]

        rows = self.typed(10, lingering(155))
        self.assertRow(rows[self.FIRMWARE], "inconclusive", "^0 in 70 ")
        self.assertRow(rows[self.TIME], "-", "^70 in 70 ")
        self.assertRow(self.typed(10, lingering(260))[self.FIRMWARE], "inconclusive", "^70 in 70 ")

    def test_one_finger_past_its_own_time_counts_alone(self):
        letter = [(1.1, 5), (1.1, 185), (0, 5), (0, 5)]
        self.assertRow(self.typed(10, letter)[self.FIRMWARE], "inconclusive", "^30 in 70 ")
        rows = self.typed(10, letter, "--try", "t=1.2/220")
        self.assertRow(rows[self.FIRMWARE], "inconclusive", "^0 in 70 ")

    def test_a_typo_is_not_graded(self):
        rows = self.score("typing", "--keys", SIX_KEYS, "--times", 10, "--text", "the cat sat at",
                          self.sentences(10, [(1.1, 5), (1.1, 260), (0, 5), (0, 5)]))
        self.assertEqual(rows[self.FIRMWARE].result, "inconclusive")
        self.assertIn("strokes were declared", self.printed.getvalue())


class Holds(Stage4):
    FIRMWARE = "HRM key held alone, firmware rule"
    TIME = "HRM key held alone, time-only 150 ms"
    EARLY = "HRM modifier up before the finger lifts"

    def held(self, letter, hold, count=20, cpm=CPM, **reading):
        raw = counts(finger(*HANDS_OFF, *hold * count), cpm=cpm, **reading)
        return self.score("holds", "--keys", letter, "--count", count, self.one_key(raw), cpm=cpm)

    def test_a_hold_is_a_modifier_at_its_time_whatever_its_depth(self):
        for letter, slowest in (("t", 180), ("a", 250)):
            for depth in (1.1, 3.4):
                rows = self.held(letter, [(depth, 34), (depth, 300), (0, 20), (0, 200)])
                self.assertRow(rows[self.FIRMWARE], "PASS", f"^20 of 20 .*slowest {slowest} ms")
                self.assertRow(rows[self.TIME], "-", "slowest 150 ms, median 150 ms$")

    def test_a_hold_let_go_before_its_time_fails(self):
        rows = self.held("t", [(3.4, 10), (3.4, 100), (0, 20), (0, 200)])
        self.assertRow(rows[self.FIRMWARE], "FAIL", "^0 of 20 holds became a modifier$")

    def test_a_hold_that_types_its_letter_first_fails(self):
        """The first press ends as a tap at the dip. Only the second one becomes the modifier."""
        dip = [(1.15, 10), (0.95, 10), (1.15, 10), (1.15, 300), (0, 20), (0, 200)]
        rows = self.held("t", dip)
        self.assertRow(rows[self.FIRMWARE], "FAIL", "^0 of 20 holds became a modifier$")

    def test_a_modifier_stays_down_under_a_relaxed_finger(self):
        """The finger also eases before the hold is decided, 34 ms after it bottoms out."""
        for eased in (3.4, 3.2, 1.8):
            for cpm in (CPM, 250):
                rows = self.held("t", [(3.4, 34), (eased, 10), (eased, 300), (0, 20), (0, 200)],
                                 cpm=cpm)
                self.assertRow(rows[self.FIRMWARE], "PASS", "^20 of 20 ")
                self.assertRow(rows[self.EARLY], "-", "^by up to 0 ms$")

    def test_a_modifier_that_drops_under_a_relaxed_finger_is_reported(self):
        """The finger eases from 1.9 mm to past the actuation point, short of half way up."""
        hold = [(1.9, 34), (1.9, 300)]
        relaxed = self.held("t", [*hold, (0.97, 10), (0.97, 300), (0, 20), (0, 200)])
        self.assertRow(relaxed[self.EARLY], "-", "^by up to 30[0-9] ms$")
        lifted = self.held("t", [*hold, (0.6, 10), (0.6, 350), (1.1, 10), (0, 12), (0, 100)])
        self.assertRow(lifted[self.EARLY], "-", "^by up to [01] ms$")

    def test_too_few_holds_are_not_graded(self):
        rows = self.held("t", [(3.4, 34), (3.4, 300), (0, 20), (0, 200)], count=19)
        self.assertRow(rows[self.FIRMWARE], "inconclusive", "needs 20$")


class CommandLine(Stage4):
    def test_the_script_prints_the_table(self):
        recording = self.one_key(counts(finger(*HANDS_OFF, *TAP * 50), sigma=2))
        run = subprocess.run([sys.executable, os.path.join(HERE, "stage4.py"), "taps",
                              "--counts-per-mm", str(CPM), "--count", "50", recording],
                             capture_output=True, text=True, check=True)
        self.assertRegex(run.stdout, r"\| RT false triggers at 0.2 mm \| 0 in 50 taps.*\| "
                                     r"0/1000 \| >1/100 \| inconclusive \|")

    def refused(self, *argv):
        with self.assertRaises(SystemExit) as refusal, \
                contextlib.redirect_stderr(io.StringIO()) as err:
            self.score(*argv)
        self.assertNotIn(refusal.exception.code, (0, None))
        return f"{refusal.exception.code} {err.getvalue()}"

    def test_a_table_that_is_not_a_stream_is_refused(self):
        path = os.path.join(self.scratch, "noise.csv")
        with open(path, "w", newline="") as f:
            f.write("# noise {}\n")
            csv.writer(f).writerows([["round", "channel", "n"], [1, 2, 3]])
        self.assertIn("not a stream", self.refused("taps", "--count", 1, path))

    def test_a_recording_given_twice_is_refused(self):
        path = self.one_key(counts(finger(*HANDS_OFF, *TAP)))
        self.assertIn("twice", self.refused("taps", "--count", 1, path, path))

    def test_text_with_a_letter_on_no_key_is_refused(self):
        self.assertIn("i", self.refused("typing", "--keys", SIX_KEYS, "--times", 1, "--text",
                                        "the cat sits", self.sentences(1, LETTER)))


if __name__ == "__main__":
    unittest.main()
