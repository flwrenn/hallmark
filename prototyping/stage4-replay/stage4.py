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
from collections import Counter, defaultdict
from dataclasses import dataclass
from itertools import pairwise

HERE = os.path.dirname(os.path.abspath(__file__))
FIRMWARE = os.path.join(os.path.dirname(os.path.dirname(HERE)), "firmware")
FIRMWARE_MODULES = ("calibration", "rapid_trigger", "home_row_mod", "socd", "keymap_config",
                    "keymap", "pipeline", "he_scan")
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
FIRMWARE_RULE = "firmware rule"
# The usual home row mod on a plain switch: no rapid trigger, and a hold after 150 ms.
TIME_ONLY = "time-only 150 ms"
RULES = {FIRMWARE_RULE: {}, TIME_ONLY: {"rule": "150", "sensitivity": "off"}}
# What README.md wires to channels 0 to 5 of Stage 2, and the shortcuts across the hands it has.
DEFAULT_KEYS = "thecas"
DEFAULT_PAIRS = "th sh ah ec"
# A key with no home row mod, which reaches the host at each press. taps replays as this one.
PLAIN_KEY = "g"
# What --keys and the replay program call the Space key.
SPACE = "_"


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
class Press:
    """One press of a key and what the host made of it. Times are t_ms.

    down      the firmware saw the key go down
    sent      the press reached the host
    modifier  it went out as the key's modifier, and not as its letter
    under     the keys that held a modifier when it went out
    mods      the modifiers in that report, as the host sees them
    up        the firmware saw the key go up
    released  its release reached the host
    """
    key: int
    down: int
    sent: int
    modifier: bool
    under: frozenset
    mods: int
    up: float = math.inf
    released: float = math.inf


@dataclass
class Strokes:
    """What the finger did. peaks has each stroke's depth in counts, starts and ends the t_ms at
    which it left rest and came back, lifts the t_ms at which it first came up to half its depth,
    and valleys the t_ms of the lowest point between neighbours."""
    peaks: list
    starts: list
    lifts: list
    ends: list
    valleys: list

    def outcomes(self, presses):
        """The Outcome of each stroke, and nothing when the strokes were not clear."""
        found = [Outcome([], *times) for times in zip(self.starts, self.lifts, self.ends)]
        for press in presses if found else ():
            found[bisect_left(self.valleys, press.down)].presses.append(press)
        return found


@dataclass
class Track:
    """One key in one recording. raw rises as the key is pressed deeper."""
    raw: list
    sigma: float
    strokes: Strokes


@dataclass
class Take:
    """One recording of the keys being graded. samples is the replay program's input, and tracks
    has the Track of each channel."""
    path: str
    samples: str
    tracks: dict


@dataclass
class Outcome:
    """What the firmware made of one stroke."""
    presses: list
    start: int
    lift: int
    end: int

    def activation_ms(self):
        """Time from the first press to its modifier, or inf when it typed its letter."""
        if not self.presses or not self.presses[0].modifier:
            return math.inf
        return self.presses[0].sent - self.presses[0].down

    def early_ms(self):
        """The longest time the modifier was up between its first press and the finger's lift."""
        held = [p for p in self.presses if p.modifier]
        gaps = [min([q.sent for q in held if q.sent > p.released] + [self.lift]) - p.released
                for p in held]
        return max([0, *gaps])

    def shortcut_wait_ms(self, modifier, key, mods):
        """How long after its press this stroke reached the host as a shortcut with key, whose
        stroke is modifier and which holds mods. inf when it came out as anything else, or more
        than once. Another key may hold mods too, and does not stand in for key."""
        if len(self.presses) != 1 or any(not p.modifier for p in modifier.presses):
            return math.inf
        (press,) = self.presses
        right = not press.modifier and key in press.under and press.mods == mods
        return press.sent - press.down if right else math.inf


@dataclass
class TapScore:
    mm: float
    taps: int
    pressed: int
    false: int
    shallow: int


def compile_program(directory, name="replay", modules=FIRMWARE_MODULES):
    """Builds name.c with the firmware modules of the working tree. Returns its path."""
    binary = os.path.join(directory, name)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                    "-I", os.path.join(FIRMWARE, "include"), "-o", binary,
                    os.path.join(HERE, f"{name}.c"),
                    *(os.path.join(FIRMWARE, "src", f"{m}.c") for m in modules)],
                   check=True)
    return binary


def match_presses(settings, edges, reports):
    """Every Press, in order.

    The keymap applies presses and releases in the order it was fed them, and each makes one
    report. So the nth report belongs to the nth edge. Edges past the last report still waited
    when the recording ended, so their presses were never sent.
    """
    presses, on = [], {}
    for (t, is_down, _, key), (sent, mods, usages) in zip(edges, reports, strict=False):
        if is_down:
            under = frozenset(k for k, p in on.items() if p.modifier)
            on[key] = Press(key, t, sent, settings[key]["usage"] not in usages, under, mods)
            presses.append(on[key])
        else:
            on[key].up = t
            on.pop(key).released = sent
        expected = (sum({settings[k]["modifier"] for k, p in on.items() if p.modifier}),
                    {settings[k]["usage"] for k, p in on.items() if not p.modifier})
        if (mods, usages) != expected:
            sys.exit(f"the report at {sent} ms is not what one key going down or up makes. "
                     "Does the layout have combos or SOCD pairs on these keys?")
    return presses + [Press(key, t, math.inf, False, frozenset(), 0)
                      for t, is_down, _, key in edges[len(reports):] if is_down]


class Replay:
    """The replay program at one counts/mm."""

    def __init__(self, binary, counts_per_mm):
        self.binary = binary
        self.counts_per_mm = counts_per_mm

    def run(self, samples, keys, sensitivity="-", rule="firmware"):
        """The lines the program prints, as (kind, fields)."""
        run = subprocess.run([self.binary, str(self.counts_per_mm), str(sensitivity), rule, *keys],
                             input=samples, capture_output=True, text=True)
        if run.returncode:
            sys.exit(run.stderr.strip())
        return [(kind, fields) for kind, *fields in map(str.split, run.stdout.splitlines())]

    def __call__(self, samples, keys, **settings):
        """The thresholds every key shares and those of each key, in counts, and every Press."""
        found = defaultdict(list)
        for kind, fields in self.run(samples, keys, **settings):
            if kind in ("config", "key"):
                found[kind].append({k: int(v) for k, v in (f.split("=") for f in fields)})
            elif kind == "report":
                t, mods, *usages = map(int, fields)
                found[kind].append((t, mods, set(usages)))
            else:
                t, key, order = map(int, fields)
                found["edge"].append((t, kind == "down", order, key))
        return found["config"][0], found["key"], match_presses(found["key"], sorted(found["edge"]),
                                                               found["report"])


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


NO_STROKES = Strokes([], [], [], [], [])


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
        return NO_STROKES, (
            f"{count} strokes were declared. The readings show {len(whole)}, the smallest "
            f"{smallest / counts_per_mm:.2f} mm, and other movements up to "
            f"{largest_other / counts_per_mm:.2f} mm. Record it again")
    peaks = sorted(i for _, i in moves)
    valleys = [min(range(a, b), key=depth.__getitem__) for a, b in pairwise(peaks)]
    starts = [next((i for i in range(peak, begin, -1) if depth[i] <= rest_zone), begin)
              for peak, begin in zip(peaks, [0, *valleys])]

    def first_up_to(level):
        return [next((i for i in range(peak, end) if depth[i] <= level(peak)), end - 1)
                for peak, end in zip(peaks, [*valleys, len(depth)])]

    lifts = first_up_to(lambda peak: depth[peak] / 2)
    ends = first_up_to(lambda _: rest_zone)
    return Strokes([depth[i] for i in peaks],
                   *([t_ms[i] for i in times] for times in (starts, lifts, ends, valleys))), problem


def read_track(rec, channel, count, counts_per_mm):
    """One key's Track, and why it supports no grade. With a count of 0 it has no strokes."""
    raw = rec.columns[channel]
    if max(raw) > ADC_MAX or min(raw) < 0:
        sys.exit(f"{rec.path} ch{channel} has a reading outside 0 to {ADC_MAX}")
    head = raw[:REST_MS]
    rest = statistics.median(head)
    if rest - min(raw) > max(raw) - rest:
        raw = [ADC_MAX - x for x in raw]
        rest = ADC_MAX - rest
    noise = max(SETTLE_SIGMAS * diff_sigma(head), SETTLE_FLOOR_COUNTS)
    strokes, problem = NO_STROKES, None
    if count:
        strokes, problem = find_strokes(rec.t_ms, [x - rest for x in raw], count, noise,
                                        counts_per_mm)
    spread = max(head) - min(head)
    if raw[-1] - rest > REST_ZONE_MM * counts_per_mm:
        problem = "the key was still down at the end"
    if spread > noise:
        problem = f"the key moved {spread} counts in the hands-off second"
    return Track(raw, statistics.stdev(head), strokes), problem


def read_takes(args, counts):
    """The Take of every recording, with counts strokes on each channel. A problem makes the
    graded rows inconclusive."""
    takes = []
    for rec in args.recordings:
        tracks = {}
        for channel, count in counts.items():
            tracks[channel], problem = read_track(rec, channel, count, args.counts_per_mm)
            if problem:
                args.problems.append(f"{rec.path} ch{channel}: {problem}")
        scans = zip(rec.t_ms, *(track.raw for track in tracks.values()))
        takes.append(Take(rec.path, "".join(" ".join(map(str, s)) + "\n" for s in scans), tracks))
    return takes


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


def score_taps(replay, takes, channel, mm):
    score = TapScore(mm, 0, 0, 0, 0)
    for take in takes:
        config, _, presses = replay(take.samples, [PLAIN_KEY], sensitivity=mm)
        strokes = take.tracks[channel].strokes
        for peak, outcome in zip(strokes.peaks, strokes.outcomes(presses)):
            score.taps += 1
            score.pressed += bool(outcome.presses)
            score.false += max(len(outcome.presses) - 1, 0)
            score.shallow += not outcome.presses and peak < config["actuation"]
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
    takes = read_takes(args, {args.channel: args.count})
    sigma = statistics.median(take.tracks[args.channel].sigma for take in takes)
    calculated = max(1, 3 * sigma) / args.counts_per_mm
    scores = [score_taps(replay, takes, args.channel, mm) for mm in (calculated, *SENSITIVITIES_MM)]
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


def key_arguments(args):
    """The replay program's KEY arguments, in channel order."""
    return [letter + ("={}/{}".format(*args.tries[letter]) if letter in args.tries else "")
            for letter in args.keys.values()]


def home_row_keys(replay, args):
    """The letters of --keys that have a home row mod, each with its thresholds."""
    _, settings, _ = replay("", key_arguments(args))
    return {letter: s for letter, s in zip(args.keys.values(), settings) if s["home_row"]}


def replay_keys(replay, args, home_row, count_of):
    """What each rule made of every recording: for each one, the Outcome of each stroke by letter.

    All keys replay together, so one can decide another. count_of gives the strokes that each
    letter has in a recording."""
    counts = {channel: count_of(letter) for channel, letter in args.keys.items()}
    unused = set(args.tries) - {letter for letter in home_row if count_of(letter)}
    if unused:
        sys.exit(f"--try names {', '.join(sorted(unused))}, which is not a graded key")
    takes = read_takes(args, counts)
    seen = {rule: [] for rule in RULES}
    for rule, settings in RULES.items():
        for take in takes:
            _, _, presses = replay(take.samples, key_arguments(args), **settings)
            outcomes = {}
            for key, (channel, letter) in enumerate(args.keys.items()):
                mine = [p for p in presses if p.key == key]
                outcomes[letter] = take.tracks[channel].strokes.outcomes(mine)
                if mine and not counts[channel] and rule == FIRMWARE_RULE:
                    args.problems.append(f"{take.path} ch{channel}: {letter} went down "
                                         f"{len(mine)} times, and no stroke was declared on it")
                if any(p.sent == math.inf for p in mine):
                    args.problems.append(f"{take.path} ch{channel}: {letter} had not reached the "
                                         f"host at the end, {rule}")
            seen[rule].append(outcomes)
    for channel, letter in args.keys.items():
        if letter in home_row and counts[channel]:
            print_key(args, channel, letter, home_row[letter], takes,
                      [o for take in seen[FIRMWARE_RULE] for o in take[letter]])
    return seen


def print_key(args, channel, letter, settings, takes, outcomes):
    peaks = [p / args.counts_per_mm for t in takes for p in t.tracks[channel].strokes.peaks]
    depths = f"{min(peaks):.2f} to {max(peaks):.2f} mm deep, " if peaks else ""
    print(f"  {letter} (ch{channel}): {len(peaks)} strokes, {depths}"
          f"{sum(not o.presses for o in outcomes)} never pressed, "
          f"{sum(len(o.presses) > 1 for o in outcomes)} pressed more than once, "
          f"{sum(any(p.modifier for p in o.presses) for o in outcomes)} became the modifier. "
          f"A hold is {settings['hold_ms']} ms, or a tap of the other hand or a thumb while past "
          f"{settings['hold_depth'] / args.counts_per_mm:.2f} mm")


def spread(times):
    return f"slowest {max(times)} ms, median {statistics.median(times):.0f} ms"


def measure_typing(replay, args):
    text = args.text.lower()
    missing = sorted({c for c in text if c.isalpha()} - set(args.keys.values()))
    if missing:
        sys.exit(f"no channel in --keys has {', '.join(missing)}")
    home_row = home_row_keys(replay, args)
    seen = replay_keys(replay, args, home_row,
                       lambda letter: text.replace(" ", SPACE).count(letter) * args.times)
    rows = []
    for rule, takes in seen.items():
        outcomes = [o for take in takes for letter in home_row for o in take[letter]]
        typed = sum(bool(o.presses) for o in outcomes)
        false = sum(p.modifier for o in outcomes for p in o.presses)
        metric = f"HRM false activations, {rule}"
        measured = f'{false} in {typed} home row keystrokes of "{args.text}"'
        if rule == TIME_ONLY:
            rows.append(Row(metric, measured, "-", "-", "-"))
        else:
            rows.append(Row(metric, measured + needs(typed, KEYSTROKES_TO_PASS),
                            "<1/500 keystrokes", ">1/50",
                            grade_errors(false, typed, false * 500 < typed,
                                         KEYSTROKES_TO_PASS, 50)))
    return rows


def grade_holds(delays):
    if math.inf in delays:
        return "FAIL"
    return "PASS" if len(delays) >= HOLDS_TO_PASS else "inconclusive"


def find_overlap(take):
    """The letters of two keys that the firmware saw down at once, or None."""
    presses = sorted(((p.down, p.up, letter) for letter, outcomes in take.items()
                      for o in outcomes for p in o.presses))
    return next(((a, b) for (_, up, a), (down, _, b) in pairwise(presses) if down < up), None)


def measure_holds(replay, args):
    home_row = home_row_keys(replay, args)
    seen = replay_keys(replay, args, home_row,
                       lambda letter: args.count if letter in home_row else 0)
    for rec, take in zip(args.recordings, seen[FIRMWARE_RULE]):
        if overlap := find_overlap(take):
            args.problems.append(f"{rec.path}: {' and '.join(overlap)} were down at once, so "
                                 "neither was held alone")
    rows = []
    for rule, takes in seen.items():
        delays = [o.activation_ms() for take in takes for letter in home_row for o in take[letter]]
        reached = [d for d in delays if d < math.inf]
        measured = f"{len(reached)} of {len(delays)} holds became a modifier"
        if reached:
            measured += f", {spread(reached)}"
        metric = f"HRM key held alone, {rule}"
        if rule == TIME_ONLY:
            rows.append(Row(metric, measured, "-", "-", "-"))
        else:
            rows.append(Row(metric, measured + needs(len(delays), HOLDS_TO_PASS),
                            "every hold is a modifier", "a hold is not", grade_holds(delays)))
    early = max((o.early_ms() for take in seen[FIRMWARE_RULE] for letter in home_row
                 for o in take[letter]), default=0)
    rows.append(Row("HRM modifier up before the finger lifts", f"by up to {early} ms",
                    "-", "-", "-"))
    return rows


def shortcut_waits(args, home_row, sequence, take):
    """(pair, ms until its second key reached the host) for each shortcut of one recording, and
    the first one whose keys were never off rest together. Nothing when the strokes were not
    clear."""
    letters = [*args.keys.values()]
    strokes = {letter: iter(outcomes) for letter, outcomes in take.items()}
    waits = []
    if any(not take[letter] for pair in sequence for letter in pair):
        return waits, None
    for i, (modifier, key) in enumerate(sequence):
        held, tapped = next(strokes[modifier]), next(strokes[key])
        if held.end <= tapped.start or tapped.end <= held.start:
            return [], f"{modifier} and {key} were never down together in shortcut {i + 1}"
        waits.append((modifier + key, tapped.shortcut_wait_ms(
            held, letters.index(modifier), home_row[modifier]["modifier"])))
    return waits, None


def describe_waits(waits):
    right = [w for w in waits if w < math.inf]
    return (f"{len(right)} of {len(waits)} came out right"
            + (f". From the key's press to the host: {spread(right)}" if right else ""))


def measure_shortcuts(replay, args):
    home_row = home_row_keys(replay, args)
    plain = sorted({modifier for modifier, _ in args.pairs} - set(home_row))
    if plain:
        sys.exit(f"{', '.join(plain)} has no home row mod to hold in --pairs")
    sequence = args.pairs * args.times
    presses = Counter(letter for pair in sequence for letter in pair)
    rows = []
    for rule, takes in replay_keys(replay, args, home_row, presses.__getitem__).items():
        waits = []
        for rec, take in zip(args.recordings, takes):
            found, problem = shortcut_waits(args, home_row, sequence, take)
            waits += found
            if problem and rule == FIRMWARE_RULE:
                args.problems.append(f"{rec.path}: {problem}")
        if rule == FIRMWARE_RULE:
            for modifier, key in args.pairs:
                mine = [w for pair, w in waits if pair == modifier + key]
                print(f"  {modifier}+{key}: {describe_waits(mine)}")
        rows.append(Row(f"HRM shortcuts, {rule}", describe_waits([w for _, w in waits]),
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
    """Channel to letter, from one character per channel. Space is a letter here."""
    keys = {c: k for c, k in enumerate(text.lower()) if k != "."}
    if not keys or not all("a" <= k <= "z" or k == SPACE for k in keys.values()):
        raise argparse.ArgumentTypeError(f"{text} is not a letter, {SPACE} or . for each channel")
    if len(set(keys.values())) != len(keys):
        raise argparse.ArgumentTypeError(f"{text} names a letter twice")
    return keys


def key_pairs(text):
    pairs = text.lower().split()
    if not pairs or any(len(p) != 2 or p[0] == p[1] for p in pairs):
        raise argparse.ArgumentTypeError(f"{text} is not pairs of two keys, such as {DEFAULT_PAIRS}")
    return [tuple(p) for p in pairs]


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
    shortcuts = commands.add_parser("shortcuts", help="a key tapped under a held modifier: how "
                                                      "late it reaches the host")
    taps.set_defaults(measure=measure_taps)
    typing.set_defaults(measure=measure_typing)
    holds.set_defaults(measure=measure_holds)
    shortcuts.set_defaults(measure=measure_shortcuts)
    for sub in (taps, typing, holds, shortcuts):
        sub.add_argument("--counts-per-mm", type=counts_per_mm, required=True,
                         help="Stage 1 usable range divided by the switch's 3.4 mm of travel")
    taps.add_argument("--count", type=positive, required=True, help="taps in each recording")
    taps.add_argument("--channel", type=int, default=0, help="channel that was tapped (default 0)")
    for sub in (typing, holds, shortcuts):
        sub.add_argument("--keys", type=key_letters, default=DEFAULT_KEYS,
                         help="letter on each channel from 0, with _ for Space and . for a channel "
                              "to leave out (default: %(default)s)")
        sub.add_argument("--try", dest="tries", type=hold_try, action="append", default=[],
                         metavar="LETTER=MM/MS", help="hold thresholds to use for one key")
    typing.add_argument("--text", default="the cat sat", help="what was typed (default: %(default)s)")
    typing.add_argument("--times", type=positive, required=True,
                        help="times the text was typed in each recording")
    holds.add_argument("--count", type=positive, required=True,
                       help="holds of each home row key in each recording")
    shortcuts.add_argument("--pairs", type=key_pairs, default=DEFAULT_PAIRS,
                           help="the shortcuts in the order you made them, each as the key you "
                                "held and the key you tapped (default: %(default)s)")
    shortcuts.add_argument("--times", type=positive, required=True,
                           help="times you made the whole list in each recording")
    for sub in (taps, typing, holds, shortcuts):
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
    if args.command == "shortcuts":
        missing = sorted({letter for pair in args.pairs for letter in pair}
                         - set(args.keys.values()))
        if missing:
            ap.error(f"no channel in --keys has {', '.join(missing)}")
    return args


def score(argv):
    """The rows for one command line. Any recording with a problem leaves no row graded."""
    args = parse(argv)
    with tempfile.TemporaryDirectory() as directory:
        rows = args.measure(Replay(compile_program(directory), args.counts_per_mm), args)
    for problem in args.problems:
        print(f"  WARNING: {problem}")
    if args.problems:
        for row in rows:
            if row.result != "-":
                row.result = "inconclusive"
    return rows


if __name__ == "__main__":
    print_table(score(sys.argv[1:]))
