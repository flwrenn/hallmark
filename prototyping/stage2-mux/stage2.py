#!/usr/bin/env python3
"""Flash the stage2-mux app and capture Stage 2 measurements to CSV.

Needs pyserial; the NCS venv has it:
    ~/.ncs/.venv/bin/python prototyping/stage2-mux/stage2.py flash
    ~/.ncs/.venv/bin/python prototyping/stage2-mux/stage2.py scan
README.md next to this file maps each measurement to a Stage 2 row.
"""

import argparse
import csv
import math
import os
import shutil
import statistics
import sys
import time
from dataclasses import dataclass, field

import serial
from serial.tools import list_ports

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
DEFAULT_UF2 = os.path.join(REPO, "build", "stage2-mux", "zephyr", "zephyr.uf2")
DEFAULT_OUT = os.path.join(REPO, "tmp", "stage2-mux")
VOLUME = "/Volumes/NICENANO"
ZEPHYR_USB_VID = 0x2FE3
REST_MS = 1000
SMOOTH_MS = 5
MIN_TRAVEL_COUNTS = 50
HOLD_SHARE = 0.9
REST_SHARE = 0.1
SWEEP_US = (0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20, 25, 30, 40, 50, 70, 100)
STEP_N = 200
MIN_STEP_COUNTS = 200
SETTLE_FLOOR_COUNTS = 1.0
CROSSTALK_PRESSES = 3
SHARED_SHARE = 0.25
EXTRA_MUXES = 2


@dataclass
class Row:
    metric: str
    measured: str
    pass_if: str
    fail_if: str
    result: str


@dataclass
class Frame:
    idx: int
    scan_ns: int
    conv_ns: int
    raw: list


@dataclass
class Press:
    start: int
    end: int
    peak: float


@dataclass
class Trace:
    raw: list
    rest: float
    sign: int
    depth: list = field(default_factory=list)

    @classmethod
    def from_raw(cls, raw):
        rest = statistics.median(raw[:REST_MS])
        smooth = moving_average(raw, SMOOTH_MS)
        sign = 1 if max(smooth) - rest >= rest - min(smooth) else -1
        trace = cls(raw, rest, sign)
        trace.depth = [sign * (x - rest) for x in smooth]
        return trace

    def travel(self):
        return max(self.depth)

    def presses(self):
        full = self.travel()
        if full < MIN_TRAVEL_COUNTS:
            return []
        hi, lo = 0.5 * full, 0.25 * full
        found, start = [], None
        for i, d in enumerate(self.depth):
            if start is None and d >= hi:
                start = i
            elif start is not None and d <= lo:
                found.append(Press(start, i, max(self.depth[start:i])))
                start = None
        return found

    def held(self):
        """Indices where the key is at least HOLD_SHARE of the way to its deepest point."""
        full = self.travel()
        return [i for i, d in enumerate(self.depth) if d >= HOLD_SHARE * full]

    def resting(self):
        full = self.travel()
        return [i for i, d in enumerate(self.depth) if d <= REST_SHARE * full]


@dataclass
class Capture:
    frames: list
    channels: list
    gaps: int

    def column(self, channel):
        pos = self.channels.index(channel)
        return [f.raw[pos] for f in self.frames]

    def trace(self, channel):
        return Trace.from_raw(self.column(channel))


def moving_average(xs, width):
    out, acc = [], 0.0
    for i, x in enumerate(xs):
        acc += x
        if i >= width:
            acc -= xs[i - width]
        out.append(acc / min(i + 1, width))
    return out


def grade(value, pass_ok, fail_bad):
    if pass_ok(value):
        return "PASS"
    if fail_bad(value):
        return "FAIL"
    return "between"


class Board:
    def __init__(self, port):
        self.port = port
        self.serial = serial.Serial(port, 115200, timeout=0.5)
        self.serial.dtr = True
        self.send("")
        time.sleep(0.3)
        self.serial.reset_input_buffer()

    def close(self):
        self.serial.close()

    def send(self, line):
        self.serial.write((line + "\n").encode())
        self.serial.flush()

    def read_line(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            line = self.serial.readline().decode(errors="replace").strip()
            if line:
                return line
        raise TimeoutError(f"no reply from {self.port} within {timeout}s")

    def expect(self, tag, timeout=5):
        while True:
            line = self.read_line(timeout)
            if line.startswith("ERR,"):
                raise RuntimeError(line)
            if line.startswith(tag + ","):
                return parse_fields(line)

    def info(self):
        self.send("info")
        return self.expect("INFO")

    def set(self, name, value):
        self.send(f"set {name} {value}")
        return self.expect("OK")

    def step(self, src, dst, n):
        self.send(f"step {src} {dst} {n}")
        return self.expect("STEP")

    def stream(self, ms, keys, on_frame=None):
        """A malformed frame is skipped, so it counts as dropped."""
        self.send(f"stream {ms}")
        self.expect("STREAM_START")
        frames, next_idx, dropped = [], 0, 0
        while True:
            line = self.read_line(5)
            if line.startswith("F,"):
                frame = parse_frame(line, keys)
                if frame is None:
                    continue
                dropped += frame.idx - next_idx
                next_idx = frame.idx + 1
                frames.append(frame)
                if on_frame:
                    on_frame(frame.idx)
            elif line.startswith("STREAM_END,"):
                end = parse_fields(line)
                end["dropped"] = str(dropped + int(end["n"]) - next_idx)
                return frames, end
            elif line.startswith("ERR,"):
                raise RuntimeError(line)


def parse_fields(line):
    return dict(part.split("=", 1) for part in line.split(",")[1:] if "=" in part)


def parse_frame(line, keys):
    """The F line's Frame, or None when a field is not an integer or there are not keys
    readings."""
    fields = line.split(",")[1:]
    if len(fields) != 3 + keys:
        return None
    try:
        idx, scan_ns, conv_ns, *raw = (int(v) for v in fields)
    except ValueError:
        return None
    return Frame(idx, scan_ns, conv_ns, raw)


def scan_channels(info):
    return [int(c) for c in info["scan"].split("-")]


def zephyr_ports():
    return [p.device for p in list_ports.comports() if p.vid == ZEPHYR_USB_VID]


def wait_for(pred, timeout, what):
    end = time.time() + timeout
    while time.time() < end:
        result = pred()
        if result:
            return result
        time.sleep(0.25)
    sys.exit(f"timeout waiting for {what}")


def pick_port(requested):
    if requested:
        return requested
    ports = zephyr_ports()
    if len(ports) != 1:
        sys.exit(f"need exactly one Zephyr serial port, found {ports}; pass --port")
    return ports[0]


def open_board(args):
    board = Board(pick_port(args.port))
    info = board.info()
    if info.get("app") != "stage2-mux":
        sys.exit(f"{board.port} does not run stage2-mux ({info}); run the flash command")
    if info["setup_err"] != "0":
        sys.exit(f"MUX address pin setup failed on the board: {info}")
    for name, value in (("settle", args.settle), ("acq", args.acq), ("os", args.os)):
        if value is not None:
            board.set(name, value)
    return board, board.info()


def flash(args):
    if not os.path.isfile(args.uf2):
        sys.exit(f"{args.uf2} missing; build first (see README.md)")
    if not os.path.isdir(VOLUME):
        port = pick_port(args.port)
        with serial.Serial(port, 115200, timeout=1) as s:
            s.dtr = True
            s.write(b"\nb\n")
            s.flush()
        print(f"sent 'b' to {port}")
        print(f"waiting for {VOLUME} (double-tap RST if it does not appear)")
        wait_for(lambda: os.path.isdir(VOLUME), 60, VOLUME)
        time.sleep(1)
    with open(os.path.join(VOLUME, "INFO_UF2.TXT")) as f:
        uf2_info = f.read()
    if "6.1.1" not in uf2_info:
        sys.exit(f"bootloader is not built for S140 6.1.1:\n{uf2_info}")
    try:
        shutil.copyfile(args.uf2, os.path.join(VOLUME, "zephyr.uf2"))
    except OSError as e:
        print(f"copy ended with {e!r}; expected once the board resets")
    wait_for(lambda: not os.path.isdir(VOLUME), 30, "the bootloader to exit")
    wait_for(zephyr_ports, 30, "the app's serial port")
    time.sleep(1)
    board, info = open_board(args)
    board.close()
    print(f"flashed {args.uf2}; {board.port} reports {info}")


def prompt(args, text):
    print(f"\n{text}")
    if not args.yes:
        input("Press Enter to start. ")


def write_csv(args, name, info, header, rows):
    os.makedirs(args.out, exist_ok=True)
    path = os.path.join(args.out, f"{name}-{time.strftime('%Y%m%d-%H%M%S')}.csv")
    with open(path, "w", newline="") as f:
        f.write(f"# {name} {info}\n")
        w = csv.writer(f)
        w.writerow(header)
        w.writerows(rows)
    print(f"raw: {path}")


def capture_stream(board, info, args, name, seconds, text):
    prompt(args, f"{name.upper()}: {text} Capture lasts {seconds} s.")

    def progress(idx):
        if idx == REST_MS:
            print("  GO")
        if idx % 1000 == 0:
            print(f"  {seconds - idx // 1000} s left", end="\r", flush=True)

    channels = scan_channels(info)
    frames, end = board.stream(seconds * 1000, len(channels), progress)
    gaps = int(end["late"]) + int(end["dropped"])
    print(f"  {len(frames)} scans, late {end['late']}, dropped {end['dropped']}")
    if gaps:
        print("  WARNING: the 1 kHz timeline has gaps; its graded rows are inconclusive")
    write_csv(args, name, {**info, "late": end["late"], "dropped": end["dropped"]},
              ["t_ms", "scan_ns", "conv_ns", *(f"ch{c}" for c in channels)],
              [[f.idx, f.scan_ns, f.conv_ns, *f.raw] for f in frames])
    if len(frames) <= REST_MS:
        sys.exit("capture shorter than the hands-off second")
    return Capture(frames, channels, gaps)


def gate(capture, rows):
    """Marks graded rows inconclusive when the capture's timeline has gaps."""
    if capture.gaps:
        for row in rows:
            if row.result != "-":
                row.result = "inconclusive"
    return rows


def measure_scan(board, info, args):
    cap = capture_stream(board, info, args, "scan", args.seconds or 2,
                         "hands off for the whole capture.")
    for c in cap.channels:
        col = cap.column(c)
        print(f"  ch{c} at rest: mean {statistics.mean(col):.1f}, "
              f"sigma {statistics.stdev(col):.2f} counts")
    return [grade_scan(cap.frames, info)]


def grade_scan(frames, info):
    """18-key time by arithmetic: three MUXes share the 6 address steps, and each extra AIN
    adds one start-and-convert per step, which is what conv_ns sums over the 6 keys."""
    worst = max(frames, key=lambda f: f.scan_ns + EXTRA_MUXES * f.conv_ns)
    t6, conv = worst.scan_ns / 1000, worst.conv_ns / 1000
    t18 = t6 + EXTRA_MUXES * conv
    median6 = statistics.median(f.scan_ns for f in frames) / 1000
    max6 = max(f.scan_ns for f in frames) / 1000
    measured = (f"{t18:.1f} us by arithmetic, not measured: 6-key scan {t6:.1f} us + "
                f"{EXTRA_MUXES} x {conv:.1f} us start-and-convert, worst of {len(frames)} scans. "
                f"6-key scan median {median6:.1f} us, max {max6:.1f} us. "
                f"3 x 6-key = {3 * max6:.1f} us if every key gets its own switch and settle. "
                f"settle {info['settle_us']} us, acq {info['acq_us']} us, "
                f"{info['oversampling']}x oversampling")
    return Row("18-key scan time", measured, "<500us", ">1000us",
               grade(t18, lambda v: v < 500, lambda v: v > 1000))


@dataclass
class SettlePoint:
    settle_us: int
    forward: dict
    back: dict


def settled_after(points, reading, reference):
    """Smallest swept delay from which every longer one reads within tolerance of settled.

    Tolerance is the larger of SETTLE_FLOOR_COUNTS and 3 standard errors of the difference
    between two means of n readings with the reading's sigma. Returns None when the longest
    delay is still off.
    """
    found = None
    for p in reversed(points):
        to = reading(p)
        n, sigma = int(to["n"]), float(to["to_sigma"])
        tol = max(SETTLE_FLOOR_COUNTS, 3 * sigma * math.sqrt(2 / n))
        if abs(float(to["to_mean"]) - reference(p)) > tol:
            break
        found = p.settle_us
    return found


def grade_settle(points, src, dst, info):
    """Each delay runs step src->dst (forward) and dst->src (back). Each reading after a switch
    is compared with the same channel's settled reading from the other step at that delay: the
    reading of the channel it was primed on for STEP_PRIME_US. The SAADC holds its sample at the
    end of acquisition, so the graded time is the delay plus acq_us. A sweep already settled at
    its first delay only bounds that time from above, so it is graded only when the bound
    passes."""
    step = min(abs(float(p.forward["from_mean"]) - float(p.back["from_mean"])) for p in points)
    if step < MIN_STEP_COUNTS:
        return Row("MUX settling", f"channels {src} and {dst} are only {step:.0f} counts apart, "
                                   f"need {MIN_STEP_COUNTS}; hold the key on channel {src} at "
                                   "bottom-out for the whole sweep", "<5us", ">20us",
                   "inconclusive")
    fwd = settled_after(points, lambda p: p.forward, lambda p: float(p.back["from_mean"]))
    back = settled_after(points, lambda p: p.back, lambda p: float(p.forward["from_mean"]))
    longest = points[-1].settle_us
    if fwd is None or back is None:
        return Row("MUX settling", f"still off after {longest} us (ch{src}->ch{dst} "
                                   f"{fwd if fwd is not None else 'unsettled'}, ch{dst}->ch{src} "
                                   f"{back if back is not None else 'unsettled'})",
                   "<5us", ">20us", "FAIL")
    worst = max(fwd, back)
    acq = int(info["acq_us"])
    result = grade(worst + acq, lambda v: v < 5, lambda v: v > 20)
    if worst == points[0].settle_us and result != "PASS":
        return Row("MUX settling", f"settled at the first swept delay ({worst} us), so the {acq} "
                                   f"us acquisition time sets the {worst + acq} us from switch to "
                                   "sample, not the MUX; rerun with --acq 3", "<5us", ">20us",
                   "inconclusive")
    measured = (f"{worst + acq} us from switch to sample: {worst} us programmed delay + {acq} us "
                f"acquisition (ch{src}->ch{dst} {fwd} us, ch{dst}->ch{src} {back} us delay), "
                f"{step:.0f}-count step, 1x oversampling")
    return Row("MUX settling", measured, "<5us", ">20us", result)


def sweep_delays(acq_us):
    """SWEEP_US plus the delays that put the switch-to-sample time on the pass and fail lines,
    so the grade never steps over a line."""
    on_lines = {5 - acq_us, 20 - acq_us}
    return sorted(set(SWEEP_US) | {d for d in on_lines if 0 <= d <= SWEEP_US[-1]})


def measure_settle(board, info, args):
    src, dst = require(args.src, "--from"), require(args.dst, "--to")
    prompt(args, f"SETTLE: hold the key on channel {src} at bottom-out for the whole sweep and "
                 f"leave channel {dst} at rest. A channel {src} tied to GND or 3.3 V needs no "
                 "hand.")
    points = []
    try:
        board.set("os", 1)
        for s in sweep_delays(int(info["acq_us"])):
            board.set("settle", s)
            p = SettlePoint(s, board.step(src, dst, args.step_n), board.step(dst, src, args.step_n))
            points.append(p)
            print(f"  {s:3d} us: ch{dst} {float(p.forward['to_mean']):8.2f} "
                  f"(settled {float(p.back['from_mean']):8.2f})  ch{src} "
                  f"{float(p.back['to_mean']):8.2f} (settled {float(p.forward['from_mean']):8.2f})")
    finally:
        board.set("settle", info["settle_us"])
        board.set("os", info["oversampling"])
    keys = ["from_mean", "to_mean", "to_sigma", "to_min", "to_max"]
    write_csv(args, "settle", {**info, "oversampling": "1"},
              ["settle_us", *(f"fwd_{k}" for k in keys), *(f"back_{k}" for k in keys)],
              [[p.settle_us, *(p.forward[k] for k in keys), *(p.back[k] for k in keys)]
               for p in points])
    return [grade_settle(points, src, dst, info)]


def shift_while_held(cap, channel, held, resting):
    col = cap.column(channel)
    return abs(statistics.median(col[i] for i in held) - statistics.median(col[i] for i in resting))


def grade_crosstalk(cap, key, near):
    """Each other channel's shift is the median of its readings while the key is held minus
    its median while the key rests. Both rows are upper bounds: far channels carry any magnetic
    coupling, and near channels carry electrical crosstalk as well."""
    t = cap.trace(key)
    presses = t.presses()
    if len(presses) < CROSSTALK_PRESSES:
        problem = f"{len(presses)} presses found on channel {key}, need {CROSSTALK_PRESSES}"
        return [Row("Electrical crosstalk", problem, "<5 counts", ">20", "inconclusive"),
                Row("Magnetic crosstalk at 19mm", problem, "<3 counts", ">10", "inconclusive")]
    held, resting = t.held(), t.resting()
    shifts = {c: shift_while_held(cap, c, held, resting) for c in cap.channels if c != key}
    for c, s in shifts.items():
        print(f"  ch{c}{' (19.05 mm)' if c in near else ''}: {s:.1f} counts")
    far = {c: s for c, s in shifts.items() if c not in near}
    rows = []
    if far:
        c = max(far, key=far.get)
        rows.append(Row("Electrical crosstalk",
                        f"{far[c]:.1f} counts on ch{c} while ch{key} is held, worst of "
                        f"{len(far)} channels farther than 19.05 mm ({len(presses)} presses)",
                        "<5 counts", ">20", grade(far[c], lambda v: v < 5, lambda v: v > 20)))
    else:
        rows.append(Row("Electrical crosstalk", "every other channel is named in --near",
                        "<5 counts", ">20", "inconclusive"))
    near_shifts = {c: s for c, s in shifts.items() if c in near}
    if near_shifts:
        c = max(near_shifts, key=near_shifts.get)
        rows.append(Row("Magnetic crosstalk at 19mm",
                        f"{near_shifts[c]:.1f} counts on ch{c} while ch{key} is held, "
                        "including any electrical crosstalk", "<3 counts", ">10",
                        grade(near_shifts[c], lambda v: v < 3, lambda v: v > 10)))
    else:
        rows.append(Row("Magnetic crosstalk at 19mm", "no channel named in --near",
                        "<3 counts", ">10", "inconclusive"))
    return rows


def measure_crosstalk(board, info, args):
    key = require(args.key, "--key")
    near = args.near or []
    scan = scan_channels(info)
    after = scan[(scan.index(key) + 1) % len(scan)]
    if after in near:
        sys.exit(f"--near includes ch{after}, which the scan reads right after ch{key}, so its "
                 "electrical carry-over would land in the magnetic row; pick another --key or "
                 f"rewire so a far channel follows ch{key}")
    cap = capture_stream(board, info, args, "crosstalk", args.seconds or 20,
                         f"hands off for the first second, then press the key on channel {key} "
                         "to bottom-out and hold it about 1 s, 5 times, releasing fully "
                         "between. Touch no other key.")
    return gate(cap, grade_crosstalk(cap, key, near))


def grade_channels(cap):
    """Every channel shows a press, the first presses arrive in channel order, and no other
    channel moves SHARED_SHARE of a channel's travel while it is held. A stuck or swapped
    address line breaks one of the three."""
    traces = {c: cap.trace(c) for c in cap.channels}
    problems, first, worst = [], {}, (0.0, None, None)
    for c, t in traces.items():
        presses = t.presses()
        if not presses:
            problems.append(f"no press on ch{c}")
            continue
        first[c] = presses[0].start
        held, travel = t.held(), t.travel()
        for o, other in traces.items():
            if o == c:
                continue
            share = max(abs(other.depth[i]) for i in held) / travel
            if share > worst[0]:
                worst = (share, o, c)
            if share >= SHARED_SHARE:
                problems.append(f"ch{o} moved {share:.0%} of ch{c}'s travel while ch{c} was held")
    order = sorted(first, key=first.get)
    if order != sorted(first):
        problems.append(f"first presses came in channel order {order}")
    if problems:
        return Row("Channels independent (#19)", "; ".join(problems),
                   "each channel shows its own key", "missing, swapped or shared", "FAIL")
    share, o, c = worst
    return Row("Channels independent (#19)",
               f"{len(first)} of {len(cap.channels)} channels pressed in channel order; worst "
               f"other channel moved {share:.1%} of the held channel's travel (ch{o} during ch{c})",
               "each channel shows its own key", "missing, swapped or shared", "PASS")


def measure_channels(board, info, args):
    cap = capture_stream(board, info, args, "channels", args.seconds or 15,
                         "hands off for the first second, then press each key to bottom-out "
                         "once, in channel order from 0, holding each about 1 s and releasing it "
                         "fully before the next.")
    return gate(cap, [grade_channels(cap)])


def measure_record(board, info, args):
    """Grades nothing: stage4-replay reads the CSV."""
    capture_stream(board, info, args, "record", args.seconds or 60,
                   "hands off for the first second, then press the keys as the procedure you "
                   "are recording for says.")
    return []


MEASUREMENTS = {
    "record": measure_record,
    "channels": measure_channels,
    "scan": measure_scan,
    "settle": measure_settle,
    "crosstalk": measure_crosstalk,
}


def require(value, flag):
    if value is None:
        sys.exit(f"this measurement needs {flag}")
    return value


def channel_list(text):
    return [int(c) for c in text.split(",") if c]


def print_table(rows):
    print("\n| Metric | Measured | Pass | Fail | Result |")
    print("|---|---|---|---|---|")
    for r in rows:
        print(f"| {r.metric} | {r.measured} | {r.pass_if} | {r.fail_if} | {r.result} |")


def run(args):
    board, info = open_board(args)
    try:
        rows = MEASUREMENTS[args.command](board, info, args)
    finally:
        board.close()
    if rows:
        print_table(rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("command", choices=["flash", *MEASUREMENTS])
    ap.add_argument("--port", help="serial port; default: the only Zephyr USB device")
    ap.add_argument("--uf2", default=DEFAULT_UF2, help=f"image to flash (default {DEFAULT_UF2})")
    ap.add_argument("--out", default=DEFAULT_OUT, help=f"CSV directory (default {DEFAULT_OUT})")
    ap.add_argument("--seconds", type=int, help="stream measurements: capture length")
    ap.add_argument("--yes", action="store_true", help="start each capture without waiting")
    ap.add_argument("--settle", type=int, help="settle delay in us after each address change")
    ap.add_argument("--acq", type=int, help="SAADC acquisition time in us")
    ap.add_argument("--os", type=int, help="SAADC oversampling: 1, 2, 4, 8 or 16")
    ap.add_argument("--from", dest="src", type=int, help="settle: channel held far off")
    ap.add_argument("--to", dest="dst", type=int, help="settle: channel at rest")
    ap.add_argument("--step-n", type=int, default=STEP_N, help="settle: switches per delay")
    ap.add_argument("--key", type=int, help="crosstalk: channel of the pressed key")
    ap.add_argument("--near", type=channel_list,
                    help="crosstalk: channels 19.05 mm from --key, comma-separated")
    args = ap.parse_args()
    if args.command == "flash":
        flash(args)
    else:
        run(args)


if __name__ == "__main__":
    main()
