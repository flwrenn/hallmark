#!/usr/bin/env python3
"""Replay Stage 1 and Stage 2 recordings through the firmware's C and grade Stage 4.

Needs a C compiler and no board:
    python3 prototyping/stage4-replay/stage4.py taps --counts-per-mm 147 --count 50 tmp/stage4/taps/*.csv
README.md next to this file has the bench procedure and says how each row is graded.
"""

import argparse
import ast
import math
import os
import statistics
import subprocess
import sys
import tempfile
from bisect import bisect_left
from collections import defaultdict
from dataclasses import dataclass
from itertools import pairwise

HERE = os.path.dirname(os.path.abspath(__file__))
FIRMWARE = os.path.join(os.path.dirname(os.path.dirname(HERE)), "firmware")
FIRMWARE_MODULES = ("calibration", "rapid_trigger", "home_row_mod", "keymap_config", "he_scan")
ADC_MAX = 4095
TRAVEL_MM = 3.4
REST_MS = 1000
SETTLE_SIGMAS = 10
SETTLE_FLOOR_COUNTS = 10
# A key above this depth is at rest. A stroke starts there, goes deeper, and comes back.
REST_ZONE_MM = 0.3
# The smallest stroke must be more than this many times as large as any other movement.
CLEAR_RATIO = 2
SENSITIVITIES_MM = (0.1, 0.2, 0.5)
TAPS_TO_PASS = 1000
KEYSTROKES_TO_PASS = 500
HOLDS_TO_PASS = 20
FIRMWARE_HOLD = ("-", "-")
# The rule of the firmware, as far as a key replayed alone shows it.
FIRMWARE_RULE = "firmware rule"
# The usual home row mod on a plain switch: no rapid trigger, and a hold after 150 ms.
TIME_ONLY = "time-only 150 ms"
TIME_ONLY_SETTINGS = {"sensitivity": "off", "hold": ("off", "150")}


@dataclass
class Row:
    metric: str
    measured: str
    pass_if: str
    fail_if: str
    result: str


@dataclass
class Recording:
    path: str
    t_ms: list
    columns: dict
    problem: str | None


@dataclass
class Strokes:
    """What the finger did. peaks has each stroke's depth in counts, lifts the t_ms at which it
    first came up to half that, and valleys the t_ms of the lowest point between neighbours."""
    peaks: list
    lifts: list
    valleys: list

    def split(self, times):
        """The times that fall in each stroke, and nothing when the strokes were not clear."""
        groups = [[] for _ in self.peaks]
        for t in times if groups else ():
            groups[bisect_left(self.valleys, t)].append(t)
        return groups


@dataclass
class Track:
    """One key in one recording. samples is the replay program's input."""
    samples: str
    sigma: float
    strokes: Strokes


@dataclass
class Outcome:
    """What the firmware made of one stroke: the t_ms of its events."""
    presses: list
    holds: list
    releases: list
    lift: int

    def activation_ms(self):
        """Time from the first press to its hold, or inf when it never became one."""
        after = [h for h in self.holds if self.presses and h >= self.presses[0]]
        return after[0] - self.presses[0] if after else math.inf

    def early_ms(self):
        """The longest time the modifier was up between its first press and the finger's lift."""
        gaps = [min([h for h in self.holds if h > r] + [self.lift]) - r
                for r in self.releases if self.holds and r > self.holds[0]]
        return max([0, *gaps])


@dataclass
class TapScore:
    mm: float
    taps: int
    pressed: int
    false: int
    shallow: int


def compile_replay(directory):
    """Builds replay.c with the firmware modules of the working tree. Returns its path."""
    binary = os.path.join(directory, "replay")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                    "-I", os.path.join(FIRMWARE, "include"), "-o", binary,
                    os.path.join(HERE, "replay.c"),
                    *(os.path.join(FIRMWARE, "src", f"{m}.c") for m in FIRMWARE_MODULES)],
                   check=True)
    return binary


class Replay:
    """The replay program at one counts/mm."""

    def __init__(self, binary, counts_per_mm):
        self.binary = binary
        self.counts_per_mm = counts_per_mm

    def __call__(self, samples, key="-", sensitivity="-", hold=FIRMWARE_HOLD):
        """The thresholds in use, in counts, and the times of each kind of event."""
        run = subprocess.run([self.binary, str(self.counts_per_mm), key, str(sensitivity), *hold],
                             input=samples, capture_output=True, text=True)
        if run.returncode:
            sys.exit(run.stderr.strip())
        first, *lines = run.stdout.splitlines()
        config = {k: int(v) for k, v in (f.split("=") for f in first.split()[1:])}
        events = defaultdict(list)
        for line in lines:
            kind, t = line.split()
            events[kind].append(int(t))
        return config, events


def load(path):
    """Parses a stream CSV. The exits are for files that are not one."""
    try:
        with open(path) as f:
            settings, header, *body = f.read().splitlines()
        info = ast.literal_eval(settings[settings.index("{"):])
        names = header.split(",")
        rows = [[int(v) for v in line.split(",")] for line in body]
    except (OSError, ValueError, SyntaxError) as e:
        sys.exit(f"cannot read {path} as a Stage 1 or Stage 2 recording: {e}")
    if names == ["t_ms", "raw"]:
        channels = {0: 1}
    elif names[:3] == ["t_ms", "scan_ns", "conv_ns"]:
        channels = {int(n.removeprefix("ch")): i for i, n in enumerate(names) if i >= 3}
    else:
        sys.exit(f"{path} is not a stream recording: its columns are {header}")
    if any(len(r) != len(names) for r in rows):
        sys.exit(f"{path} has a row without {len(names)} fields")
    if len(rows) <= REST_MS:
        sys.exit(f"{path} is shorter than the hands-off second")
    t_ms = [r[0] for r in rows]
    columns = {c: [r[i] for r in rows] for c, i in channels.items()}
    return Recording(path, t_ms, columns, timeline_problem(t_ms, info))


def timeline_problem(t_ms, info):
    if "late" not in info or "dropped" not in info:
        return "it does not say how many samples were late or dropped, so record it again"
    missing = sum(b - a - 1 for a, b in pairwise(t_ms))
    late, dropped = int(info["late"]), max(int(info["dropped"]), missing)
    if late or dropped or any(b <= a for a, b in pairwise(t_ms)):
        return f"its 1 kHz timeline has gaps ({late} late, {dropped} dropped)"
    return None


def diff_sigma(xs):
    """Noise sigma from successive differences, which a slow drift does not inflate."""
    return statistics.stdev(b - a for a, b in pairwise(xs)) / math.sqrt(2)


def prominences(depth):
    """(prominence, index) of every peak.

    A peak's prominence is its height above the highest valley that separates it from a
    higher peak. The samples join from the deepest down into runs of neighbours. Where two
    runs meet is the valley of the lower one's peak.
    """
    runs, found = {}, []
    for i in sorted(range(len(depth)), key=lambda i: -depth[i]):
        start, _, left = runs.get(i - 1, (i, i, None))
        _, end, right = runs.get(i + 1, (i, i, None))
        peaks = sorted((p for p in (left, right) if p is not None), key=lambda p: -depth[p])
        if len(peaks) == 2:
            found.append((depth[peaks[1]] - depth[i], peaks[1]))
        runs[start] = runs[end] = (start, end, peaks[0] if peaks else i)
    return [*found, (max(depth) - min(depth), runs[0][2])]


def find_strokes(t_ms, depth, count, noise, counts_per_mm):
    """The strokes in depth, and why they support no grade.

    There must be exactly count strokes from the rest zone and back, all larger than every
    other movement by CLEAR_RATIO. When all movements above noise make up the count instead,
    some are partial releases: they are returned, but a wobble looks the same.
    """
    rest_zone = REST_ZONE_MM * counts_per_mm
    whole, others = [], []
    for size, i in prominences(depth):
        if size > noise:
            is_whole = depth[i] - size <= rest_zone < depth[i]
            (whole if is_whole else others).append((size, i))
    smallest = min(whole, default=(0, 0))[0]
    largest_other = max(others, default=(0, 0))[0]
    if len(whole) == count and smallest > CLEAR_RATIO * largest_other:
        moves, problem = whole, None
    elif len(whole) + len(others) == count:
        moves = whole + others
        problem = (f"{len(others)} of {count} strokes did not go {REST_ZONE_MM} mm deep and come "
                   "back to rest, and a wobble looks the same")
    else:
        return Strokes([], [], []), (
            f"{count} strokes were declared. The readings show {len(whole)}, the smallest "
            f"{smallest / counts_per_mm:.2f} mm, and other movements up to "
            f"{largest_other / counts_per_mm:.2f} mm. Record it again")
    peaks = sorted(i for _, i in moves)
    valleys = [min(range(a, b), key=depth.__getitem__) for a, b in pairwise(peaks)]
    lifts = [next((i for i in range(peak, end) if depth[i] < depth[peak] / 2), end - 1)
             for peak, end in zip(peaks, [*valleys, len(depth)])]
    return Strokes([depth[i] for i in peaks], [t_ms[i] for i in lifts],
                   [t_ms[i] for i in valleys]), problem


def read_track(rec, channel, count, counts_per_mm):
    """One key's Track, and why it supports no grade."""
    raw = rec.columns[channel]
    if max(raw) > ADC_MAX or min(raw) < 0:
        sys.exit(f"{rec.path} ch{channel} has a reading outside 0 to {ADC_MAX}")
    head = raw[:REST_MS]
    rest = statistics.median(head)
    if rest - min(raw) > max(raw) - rest:
        raw = [ADC_MAX - x for x in raw]
        rest = ADC_MAX - rest
    noise = max(SETTLE_SIGMAS * diff_sigma(head), SETTLE_FLOOR_COUNTS)
    strokes, problem = find_strokes(rec.t_ms, [x - rest for x in raw], count, noise,
                                    counts_per_mm)
    spread = max(head) - min(head)
    if raw[-1] - rest > REST_ZONE_MM * counts_per_mm:
        problem = "the key was still down at the end"
    if spread > noise:
        problem = f"the key moved {spread} counts in the hands-off second"
    samples = "".join(f"{t} {x}\n" for t, x in zip(rec.t_ms, raw))
    return Track(samples, statistics.stdev(head), strokes), problem


def read_tracks(args, channel, count):
    """The Track of one key in every recording. A problem makes the graded rows inconclusive."""
    tracks = []
    for rec in args.recordings:
        track, problem = read_track(rec, channel, count, args.counts_per_mm)
        if problem:
            args.problems.append(f"{rec.path} ch{channel}: {problem}")
        tracks.append(track)
    return tracks


def grade_errors(errors, trials, passes, pass_trials, fail_trials):
    """Grades an error count against a pass line stated over pass_trials and a fail line of
    more than 1 in fail_trials. Too few trials still fail when the errors already seen would
    cross the fail line over fail_trials."""
    if errors * fail_trials > max(trials, fail_trials):
        return "FAIL"
    if trials < pass_trials:
        return "inconclusive"
    return "PASS" if passes else "between"


def needs(trials, pass_trials):
    return f", and a pass needs {pass_trials}" if trials < pass_trials else ""


def score_taps(replay, tracks, mm):
    score = TapScore(mm, 0, 0, 0, 0)
    for track in tracks:
        config, events = replay(track.samples, sensitivity=mm)
        for peak, presses in zip(track.strokes.peaks, track.strokes.split(events["press"])):
            score.taps += 1
            score.pressed += bool(presses)
            score.false += max(len(presses) - 1, 0)
            score.shallow += not presses and peak < config["actuation"]
    return score


def grade_min_sensitivity(scores, calculated, sigma):
    """The finest setting without a false trigger that is no finer than the calculated one."""
    clean = [s for s in scores if not s.false and s.mm >= calculated]
    finest = min(clean, key=lambda s: s.mm, default=None)
    coarsest = max(scores, key=lambda s: s.mm)
    measured = f"{calculated:.3g} mm calculated (3 x {sigma:.2f} counts), "
    if finest:
        measured += (f"{finest.mm:.3g} mm had no false trigger in {finest.pressed} taps"
                     + needs(finest.pressed, TAPS_TO_PASS))
        result = "PASS" if finest.mm <= 0.2 else "between"
        if finest.pressed < TAPS_TO_PASS:
            result = "inconclusive"
    else:
        measured += "false triggers at every setting"
        result = grade_errors(coarsest.false, coarsest.pressed, False, TAPS_TO_PASS, 100)
        if result == "between":
            result = "FAIL"
    if calculated > 0.5:
        result = "FAIL"
    return Row("RT min sensitivity", measured, "<=0.2mm", ">0.5mm", result)


def measure_taps(replay, args):
    tracks = read_tracks(args, args.channel, args.count)
    sigma = statistics.median(t.sigma for t in tracks)
    calculated = max(1, 3 * sigma) / args.counts_per_mm
    scores = [score_taps(replay, tracks, mm) for mm in (calculated, *SENSITIVITIES_MM)]
    at_calculated, *graded = scores
    rows = [
        grade_min_sensitivity(scores, calculated, sigma),
        Row(f"RT false triggers at the calculated {calculated:.3g} mm",
            f"{at_calculated.false} in {at_calculated.pressed} taps", "-", "-", "-"),
    ]
    rows += [Row(f"RT false triggers at {s.mm} mm",
                 f"{s.false} in {s.pressed} taps" + needs(s.pressed, TAPS_TO_PASS),
                 "0/1000", ">1/100",
                 grade_errors(s.false, s.pressed, s.false == 0, TAPS_TO_PASS, 100))
             for s in graded]
    rows += [Row(f"RT missed actuations at {s.mm} mm",
                 f"{s.taps - s.pressed} of {s.taps} taps"
                 + (f", {s.shallow} never reached the actuation point" if s.shallow else ""),
                 "-", "-", "-")
             for s in graded]
    return rows


def replay_home_row(replay, args, count_of):
    """The Outcome of every stroke on a home row key, under both kinds of hold."""
    outcomes = {FIRMWARE_RULE: [], TIME_ONLY: []}
    unused = set(args.tries)
    for channel, letter in args.keys.items():
        hold = args.tries.get(letter, FIRMWARE_HOLD)
        config, _ = replay("", letter, hold=hold)
        count = count_of(letter)
        if not config["home_row"] or not count:
            continue
        unused.discard(letter)
        tracks = read_tracks(args, channel, count)
        seen = {FIRMWARE_RULE: [], TIME_ONLY: []}
        for approach, settings in ((FIRMWARE_RULE, {"hold": hold}), (TIME_ONLY, TIME_ONLY_SETTINGS)):
            for track in tracks:
                _, events = replay(track.samples, letter, **settings)
                split = [track.strokes.split(events[k]) for k in ("press", "hold", "release")]
                seen[approach] += map(Outcome, *split, track.strokes.lifts)
            outcomes[approach] += seen[approach]
        print_key(args, channel, letter, config, tracks, [o.presses for o in seen[FIRMWARE_RULE]])
    if unused:
        sys.exit(f"--try names {', '.join(sorted(unused))}, which is not a graded key")
    return outcomes


def print_key(args, channel, letter, config, tracks, presses):
    peaks = [p / args.counts_per_mm for t in tracks for p in t.strokes.peaks]
    depths = f"{min(peaks):.2f} to {max(peaks):.2f} mm deep, " if peaks else ""
    print(f"  {letter} (ch{channel}): {len(peaks)} strokes, {depths}"
          f"{sum(not p for p in presses)} never pressed, "
          f"{sum(len(p) > 1 for p in presses)} pressed more than once. A hold is "
          f"{config['hold_ms']} ms, or a tap of the other hand while past "
          f"{config['hold_depth'] / args.counts_per_mm:.2f} mm")


def measure_typing(replay, args):
    text = args.text.lower()
    missing = sorted({c for c in text if c.isalpha()} - set(args.keys.values()))
    if missing:
        sys.exit(f"no channel in --keys has {', '.join(missing)}")
    rows = []
    for approach, outcomes in replay_home_row(
            replay, args, lambda letter: text.count(letter) * args.times).items():
        typed = sum(bool(o.presses) for o in outcomes)
        false = sum(len(o.holds) for o in outcomes)
        measured = f'{false} in {typed} home row keystrokes of "{args.text}"'
        metric = f"HRM false activations, {approach}"
        if approach == TIME_ONLY:
            rows.append(Row(metric, measured, "-", "-", "-"))
        else:
            rows.append(Row(metric, f"{measured}, without those a second key decides",
                            "<1/500 keystrokes", ">1/50", grade_false_holds(false, typed)))
    return rows


def grade_false_holds(false, typed):
    """Never PASS: a key replayed alone cannot show the modifiers that a second key decides."""
    grade = grade_errors(false, typed, False, KEYSTROKES_TO_PASS, 50)
    return "FAIL" if grade == "FAIL" else "inconclusive"


def grade_holds(delays):
    if math.inf in delays:
        return "FAIL"
    return "PASS" if len(delays) >= HOLDS_TO_PASS else "inconclusive"


def measure_holds(replay, args):
    rows = []
    outcomes = replay_home_row(replay, args, lambda letter: args.count)
    for approach, seen in outcomes.items():
        delays = [o.activation_ms() for o in seen]
        reached = [d for d in delays if d < math.inf]
        measured = f"{len(reached)} of {len(delays)} holds became a modifier"
        if reached:
            measured += f", slowest {max(reached)} ms, median {statistics.median(reached):.0f} ms"
        metric = f"HRM key held alone, {approach}"
        if approach == TIME_ONLY:
            rows.append(Row(metric, measured, "-", "-", "-"))
        else:
            rows.append(Row(metric, measured + needs(len(delays), HOLDS_TO_PASS),
                            "every hold is a modifier", "a hold is not", grade_holds(delays)))
    early = max((o.early_ms() for o in outcomes[FIRMWARE_RULE]), default=0)
    rows.append(Row("HRM modifier up before the finger lifts", f"by up to {early} ms",
                    "-", "-", "-"))
    return rows


def print_table(rows):
    print("\n| Metric | Measured | Pass | Fail | Result |")
    print("|---|---|---|---|---|")
    for r in rows:
        print(f"| {r.metric} | {r.measured} | {r.pass_if} | {r.fail_if} | {r.result} |")


def counts_per_mm(text):
    value = float(text)
    if not 0 < value <= ADC_MAX / TRAVEL_MM:
        raise argparse.ArgumentTypeError(
            f"{text} is not in (0, {ADC_MAX / TRAVEL_MM:.0f}], a 12-bit range over {TRAVEL_MM} mm")
    return value


def positive(text):
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError(f"{text} is not 1 or more")
    return value


def key_letters(text):
    """Channel to letter, from one character per channel."""
    keys = {c: k for c, k in enumerate(text.lower()) if k != "."}
    if not keys or not all("a" <= k <= "z" for k in keys.values()):
        raise argparse.ArgumentTypeError(f"{text} is not a letter or . for each channel")
    if len(set(keys.values())) != len(keys):
        raise argparse.ArgumentTypeError(f"{text} names a letter twice")
    return keys


def hold_try(text):
    letter, _, thresholds = text.partition("=")
    mm, _, ms = thresholds.partition("/")
    if len(letter) != 1 or not 0 < float(mm) <= TRAVEL_MM:
        raise argparse.ArgumentTypeError(f"{text} is not LETTER=MM/MS")
    return letter.lower(), (str(float(mm)), str(positive(ms)))


def parse(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = ap.add_subparsers(dest="command", required=True)
    taps = commands.add_parser("taps", help="one key tapped rapidly: the RT rows")
    typing = commands.add_parser("typing", help="letters only: HRM false activations")
    holds = commands.add_parser("holds", help="modifiers only: HRM key held alone")
    taps.set_defaults(measure=measure_taps)
    typing.set_defaults(measure=measure_typing)
    holds.set_defaults(measure=measure_holds)
    for sub in (taps, typing, holds):
        sub.add_argument("--counts-per-mm", type=counts_per_mm, required=True,
                         help="Stage 1 usable range divided by the switch's 3.4 mm of travel")
    taps.add_argument("--count", type=positive, required=True, help="taps in each recording")
    taps.add_argument("--channel", type=int, default=0, help="channel that was tapped (default 0)")
    for sub in (typing, holds):
        sub.add_argument("--keys", type=key_letters, required=True,
                         help="letter on each channel from 0, with . for a channel to leave out")
        sub.add_argument("--try", dest="tries", type=hold_try, action="append", default=[],
                         metavar="LETTER=MM/MS", help="hold thresholds to use for one key")
    typing.add_argument("--text", default="the cat sat", help="what was typed (default: %(default)s)")
    typing.add_argument("--times", type=positive, required=True,
                        help="times the text was typed in each recording")
    holds.add_argument("--count", type=positive, required=True,
                       help="holds of each home row key in each recording")
    for sub in (taps, typing, holds):
        sub.add_argument("recordings", nargs="+", type=load, metavar="CSV",
                         help="Stage 1 or Stage 2 stream recording")
    args = ap.parse_args(argv)
    if len({os.path.realpath(r.path) for r in args.recordings}) < len(args.recordings):
        ap.error("a recording is given twice")
    args.problems = [f"{r.path}: {r.problem}" for r in args.recordings if r.problem]
    wanted = {args.channel} if args.command == "taps" else set(args.keys)
    for rec in args.recordings:
        if not wanted <= set(rec.columns):
            ap.error(f"{rec.path} has channels {sorted(rec.columns)}, not {sorted(wanted)}")
    if args.command != "taps":
        args.tries = dict(args.tries)
    return args


def score(argv):
    """The rows for one command line. Any recording with a problem leaves no row graded."""
    args = parse(argv)
    with tempfile.TemporaryDirectory() as directory:
        rows = args.measure(Replay(compile_replay(directory), args.counts_per_mm), args)
    for problem in args.problems:
        print(f"  WARNING: {problem}")
    if args.problems:
        for row in rows:
            if row.result != "-":
                row.result = "inconclusive"
    return rows


if __name__ == "__main__":
    print_table(score(sys.argv[1:]))
