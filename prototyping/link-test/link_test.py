#!/usr/bin/env python3
"""Flash two bare boards, run the test of the radio link, and say what it measured.

Needs pyserial; the NCS venv has it:
    ~/.ncs/.venv/bin/python prototyping/link-test/link_test.py run
    ~/.ncs/.venv/bin/python prototyping/link-test/link_test.py report results/<file>.log
README.md next to this file says what the numbers mean.
"""

import argparse
import contextlib
import glob
import os
import random
import re
import shutil
import statistics
import subprocess
import sys
import time
from dataclasses import dataclass, field

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
RESULTS = os.path.join(HERE, "results")
VOLUMES = "/Volumes/NICENANO*"
# Bootloaders up to 0.6.2 say "S140 version 6.1.1", and later ones "S140 6.1.1".
BOOTLOADER = re.compile(r"S140 (version )?6\.1\.1\b")
TEST_IMAGE_SAYS = "Test of the link"
WINDOW_S = 2
SETTINGS = ((2, 28), (3, 28), (2, 20), (3, 20))
# WiFi channels 1, 6 and 11 cover these data channels (prototyping/README.md, Stage 6).
WIFI = {"WiFi 1": range(0, 10), "WiFi 6": range(11, 21), "WiFi 11": range(23, 33)}


@dataclass(frozen=True)
class Role:
    name: str
    board: str
    usb: tuple
    image: str


PERIPHERAL = Role("peripheral", "first", (0x2FE3, 0x0004),
                  os.path.join(REPO, "build/link-test-peripheral/firmware/zephyr/zephyr.uf2"))
CENTRAL = Role("central", "second", (0x1209, 0x0001),
               os.path.join(REPO, "build/link-test-central/firmware/zephyr/zephyr.uf2"))


# ---------------------------------------------------------------------------
# The log
# ---------------------------------------------------------------------------

@dataclass
class Window:
    """One WINDOW line. link_test.h says what each count is."""
    n: int
    limit: int
    size: int
    scans: int
    sent: int
    refused: int
    arrived: int
    events: int
    reports: int
    crc: int
    timeout: int
    nak: int
    age: int
    known: int
    longest: int
    gaps: tuple
    connection: int = 0  # tells the connections in the log apart
    came_s: int = None  # time of day at which the line came, if the log says so

    @property
    def setting(self):
        return self.limit, self.size

    @property
    def block(self):
        """The numbers start again with the peripheral, and the ages with each connection."""
        return self.connection, self.n // len(SETTINGS)

    @property
    def skipped(self):
        return self.scans - self.sent

    @property
    def lost(self):
        return self.sent - self.refused - self.arrived

    @property
    def failed(self):
        return self.crc + self.timeout + self.nak

    @property
    def unreported(self):
        return self.events - self.reports

    @property
    def empty(self):
        """
        Off by one when the report of the first or the last packet came on the other side of the
        packet, so it can be -1. Events without a report are in it, unless their packet arrived.
        """
        return self.events - self.failed - self.arrived

    def percent(self, name):
        """A count as a share of the scans, or of the events."""
        return 100 * getattr(self, name) / getattr(self, whole_of(name))

    def fault(self):
        """Why the window cannot be used, or None."""
        if self.scans < 1000:
            return "packets stopped for part of it"
        if self.reports == 0 or self.unreported > 0.005 * self.events:
            return "the controller left out reports"
        if abs(self.events - self.scans) > 0.02 * self.scans:
            return "the connection interval was not 1 ms"
        return None


def whole_of(name):
    return "events" if name in ("failed", "empty", "unreported") else "scans"


# A line that the console cut short matches none of these. The sum tells of any other damage.
COUNTS = ("n", "limit", "size", "scans", "sent", "refused", "arrived", "events", "reports", "crc",
          "timeout", "nak", "age", "known", "longest")
IS_WINDOW = "link_test: WINDOW "
WINDOW = re.compile(IS_WINDOW + " ".join(rf"{c}=(-?\d+)" for c in COUNTS) +
                    r" gaps=(?P<gaps>\d+(?:/\d+){6}) sum=(?P<sum>\d+)$")
CHANNELS = re.compile(r"link_test: CHANNELS (\d+/\d+(?:,\d+/\d+){36})$")
SIGNAL = re.compile(r"link_test: SIGNAL rssi=(-?\d+)$")


# The ages of two connections have different zeros, so each of these ends a block.
CONSOLE_OPENED = "CONSOLE opened"
NEW_CONNECTION = ("Lost the other half", "Link up:", TEST_IMAGE_SAYS, CONSOLE_OPENED)


# A board that just started waits 4 s before it says anything.
BACKLOG_COMES_S = 6

# A line with the channels covers the windows since the last one.
CHANNELS_COVER = len(SETTINGS) ** 2


@dataclass
class Log:
    windows: list = field(default_factory=list)
    channels: list = field(default_factory=list)
    signal: list = field(default_factory=list)
    link_lost: int = 0
    damaged: int = 0
    opened: int = 0  # the windows there were when the console was opened
    opened_signal: int = 0
    opened_s: int = None
    backlog: int = 0
    connection: int = 0
    errors: list = field(default_factory=list)

    def read(self, text):
        """Takes one line of a log. Returns the Window it holds, if it does."""
        text = plain(text)
        if IS_WINDOW in text:
            m = WINDOW.search(text)
            counts = dict(zip(COUNTS, map(int, m.groups()[:len(COUNTS)]))) if m else {}
            gaps = tuple(map(int, m["gaps"].split("/"))) if m else ()
            if not m or (sum(counts.values()) + sum(gaps)) % 2**32 != int(m["sum"]):
                self.damaged += 1
                return None
            window = Window(**counts, gaps=gaps)
            if self.windows and window.n <= self.windows[-1].n:
                self.connection += 1
            window.came_s = time_in(text)
            self.drop_backlog_before(window)
            window.connection = self.connection
            self.windows.append(window)
            return window
        if m := CHANNELS.search(text):
            live = self.windows[self.opened:]
            if live and live[-1].n - live[0].n >= CHANNELS_COVER - 1:
                self.channels.append([tuple(map(int, p.split("/"))) for p in m[1].split(",")])
        elif m := SIGNAL.search(text):
            self.signal.append(int(m[1]))
        elif any(words in text for words in NEW_CONNECTION):
            self.link_lost += "Lost the other half" in text
            self.connection += 1
            if CONSOLE_OPENED in text:
                self.opened, self.opened_signal = len(self.windows), len(self.signal)
                self.opened_s = time_in(text)
        elif "<err>" in text:
            self.errors.append(text)
        return None

    def drop_backlog_before(self, window):
        """
        A board keeps its last few lines until a console reads them, and they can be from before the
        boards were moved. Between them and the live ones the numbers jump further than time has
        passed. A line lost on the way leaves a jump too, and takes its time. Old lines come as soon
        as the console is opened, so no later jump counts.
        """
        old = self.windows[self.opened:]
        if old and None not in (self.opened_s, old[-1].came_s, window.came_s):
            at_once = (old[-1].came_s - self.opened_s) % 86400 <= BACKLOG_COMES_S
            passed_s = (window.came_s - old[-1].came_s) % 86400
            if at_once and (window.n - old[-1].n) * WINDOW_S > passed_s + 3:
                self.backlog += len(old)
                del self.windows[self.opened:]
        if len(self.windows) == self.opened:
            del self.signal[self.opened_signal:]

    def usable(self):
        return [w for w in self.windows if w.fault() is None]


def time_in(text):
    """The time of day at the start of a line of a saved log, in seconds, or None."""
    m = re.match(r"(\d\d):(\d\d):(\d\d) ", text)
    return int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3]) if m else None


def plain(text):
    return re.sub(r"\x1b\[[0-9;]*m", "", text).strip()


# ---------------------------------------------------------------------------
# The report
# ---------------------------------------------------------------------------

def blocks_of(windows):
    """The blocks in which every setting has a usable window, as {setting: window}."""
    blocks = {}
    for w in windows:
        blocks.setdefault(w.block, {})[w.setting] = w
    return [b for b in blocks.values() if len(b) == len(SETTINGS)]


def difference(blocks, value, high, low, rounds=2000):
    """Mean of high minus low within each block, and its 95% interval over the blocks."""
    each = [statistics.fmean(value(b[s]) for s in high) - statistics.fmean(value(b[s]) for s in low)
            for b in blocks]
    dice = random.Random(165)
    means = sorted(statistics.fmean(dice.choices(each, k=len(each))) for _ in range(rounds))
    return statistics.fmean(each), means[int(0.025 * rounds)], means[int(0.975 * rounds) - 1]


# The first one decides, because the keyboard sends 28 bytes.
COMPARISONS = (
    ("3 in flight against 2, at 28 bytes", ((3, 28),), ((2, 28),)),
    ("3 in flight against 2, at 20 bytes", ((3, 20),), ((2, 20),)),
    ("20 bytes against 28, at 2 in flight", ((2, 20),), ((2, 28),)),
)
SHARES = (("arrived", "scans that arrived"), ("skipped", "scans never sent"),
          ("refused", "packets the stack refused"), ("lost", "packets lost after sending"),
          ("failed", "events that failed on the air"),
          ("empty", "events with nothing new in them"), ("unreported", "events without a report"))


# The interval of a few blocks comes out too narrow, and then chance passes for an effect.
MIN_BLOCKS = 10
TOO_FEW = f"The settings are not compared, because that takes {MIN_BLOCKS} whole blocks."


# The whole interval has to be beyond this. How the scans fall between the events makes as much.
MATTERS_MS = 0.1


def verdict(blocks):
    """The rule for the limit, as README.md has it."""
    mean, least, most = difference(blocks, lambda w: w.known / 1000, *COMPARISONS[0][1:])
    if most <= -MATTERS_MS:
        return f"By the rule: 3 in flight, because the newest scan is {-mean:.2f} ms younger."
    if least >= MATTERS_MS:
        return f"By the rule: 2 in flight, because with 3 the newest scan is {mean:.2f} ms older."
    return "By the rule: 2 in flight, because the two do not differ enough to matter."


def table(head, rows):
    return ["| " + " | ".join(head) + " |", "|" + "---|" * len(head)] + [
        "| " + " | ".join(r) + " |" for r in rows]


def report(log):
    """The whole report, as lines of Markdown."""
    good = log.usable()
    blocks = blocks_of(good)
    faults = [w.fault() for w in log.windows if w.fault()]
    out = [f"{len(good)} usable windows, {len(blocks) * len(SETTINGS)} of them in {len(blocks)} whole blocks. "
           f"{len(faults)} left out" + (f": {', '.join(sorted(set(faults)))}." if faults else ".") +
           (f" {log.damaged} more came damaged." if log.damaged else "") +
           (f" {log.backlog} more were from before the console was opened." if log.backlog else ""),
           f"The link was lost {log.link_lost} times."]
    if log.signal:
        out.append(f"Signal at the central: {min(log.signal)} to {max(log.signal)} dBm, "
                   f"median {statistics.median(log.signal):.0f}.")
    if log.errors:
        out.append(f"The console showed {len(log.errors)} errors. The first: {log.errors[0]}")
    if not blocks:
        return out + ["", TOO_FEW]

    rows = []
    for setting in SETTINGS:
        ws = [b[setting] for b in blocks]
        rows.append([f"{setting[0]} in flight, {setting[1]} bytes", str(len(ws))] + [
            f"{100 * total(ws, name):.2f}%" for name, _ in SHARES] + [
            f"{max(w.longest for w in ws) / 1000:.0f} ms", str(sum(w.gaps[-1] for w in ws))])
    whole = [w for b in blocks for w in b.values()]
    out += ["", f"In the whole blocks {100 * total(whole, 'arrived'):.2f}% of the scans arrived, and "
            f"{100 * total(whole, 'failed'):.2f}% of the events failed."]
    out += [""] + table(["Setting", "Windows"] + [words for _, words in SHARES] +
                        ["longest gap", "gaps above 20 ms"], rows)

    if len(blocks) < MIN_BLOCKS:
        return out + ["", TOO_FEW, ""] + air(log)

    rows = []
    for words, high, low in COMPARISONS:
        cells = []
        for name, _ in SHARES:
            mean, least, most = difference(blocks, lambda w, n=name: w.percent(n), high, low)
            cells.append(f"{mean:+.2f} ({least:+.2f} to {most:+.2f})")
        for name in ("age", "known"):
            mean, least, most = difference(blocks, lambda w, n=name: getattr(w, n) / 1000, high, low)
            cells.append(f"{mean:+.2f} ms ({least:+.2f} to {most:+.2f})")
        rows.append([words] + cells)
    out += ["", "Differences within a block, in points, with 95% intervals:", ""]
    out += table(["Change"] + [words for _, words in SHARES] +
                 ["age of a scan at arrival", "age of the newest scan at the central"], rows)
    return out + ["", verdict(blocks), ""] + air(log)


def total(windows, name):
    """The share over all windows together, as percent() has it for one."""
    return (max(0, sum(getattr(w, name) for w in windows)) /
            sum(getattr(w, whole_of(name)) for w in windows))


def air(log):
    """Which channels the failed events were on."""
    out = []
    if log.channels:
        failed = [sum(c[i][0] for c in log.channels) for i in range(37)]
        events = [sum(c[i][1] for c in log.channels) for i in range(37)]
        share = [100 * f / e if e else 0 for f, e in zip(failed, events)]
        out.append("Failed events by data channel, in percent: " +
                   ", ".join(f"{i}: {s:.1f}" for i, s in enumerate(share)) + ".")
        rest = set(range(37)).difference(*WIFI.values())
        for name, channels in list(WIFI.items()) + [("the other channels", sorted(rest))]:
            f, e = sum(failed[i] for i in channels), sum(events[i] for i in channels)
            out.append(f"- {name}: {100 * f / e if e else 0:.2f}% of {e} events failed.")
    return out


# ---------------------------------------------------------------------------
# Talking to the person at the desk
# ---------------------------------------------------------------------------

def sound(name, times=1):
    for _ in range(times):
        subprocess.run(["afplay", f"/System/Library/Sounds/{name}.aiff"], check=False)


def speak(words):
    subprocess.run(["say", words], check=False)


def show(text):
    print(f"\r\033[K{time.strftime('%H:%M:%S')}  {text}", flush=True)


def needs_you(words):
    """Two low sounds, and the words spoken and shown."""
    show(f">>> {words}")
    sound("Sosumi", 2)
    speak(words)


def went_well(words):
    """One clear sound."""
    show(words)
    sound("Glass")


def wait(ready, words, every_s=45):
    """Waits for ready() and returns what it did. Asks at the start and again every every_s."""
    asked = -every_s
    while not (found := ready()):
        if time.monotonic() - asked >= every_s:
            needs_you(words)
            asked = time.monotonic()
        time.sleep(0.1)
    return found


# ---------------------------------------------------------------------------
# The boards
# ---------------------------------------------------------------------------

def port_of(role, number=None):
    """The port of a board with the role's USB ids, and with that serial number if one is given."""
    from serial.tools import list_ports
    return next((p for p in list_ports.comports() if (p.vid, p.pid) == role.usb and
                 number in (None, p.serial_number)), None)


def open_port(device):
    import serial
    port = serial.Serial(device, 115200, timeout=0.1)
    port.dtr = True
    return port


def lines_of(console):
    """Each whole line of the console, and None while none has ended."""
    held = b""
    while True:
        held += console.readline()
        if held.endswith(b"\n"):
            yield plain(held.decode(errors="replace"))
            held = b""
        else:
            yield None


def drive():
    """The bootloader's drive once it can be read."""
    found = [v for v in glob.glob(VOLUMES) if os.path.isfile(os.path.join(v, "INFO_UF2.TXT"))]
    return found[0] if len(found) == 1 else None


def until(ready, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if found := ready():
            return found
        time.sleep(0.1)
    return None


def runs_the_test(role, seconds=15):
    """The USB serial number of the board if its console says that it starts this test, or None."""
    port = until(lambda: port_of(role), seconds)
    if port is None:
        return None
    time.sleep(0.3)
    try:
        with open_port(port.device) as console:
            end = time.monotonic() + seconds
            for text in lines_of(console):
                if TEST_IMAGE_SAYS in (text or ""):
                    return port.serial_number
                if time.monotonic() > end:
                    return None
    except OSError:
        pass
    return None


def flash(role, ask=None):
    """Writes the image of role to the next board in the bootloader. Returns its serial number."""
    ask = ask or f"Connect the {role.board} board, and double tap its reset pad."
    while True:
        where = wait(drive, ask)
        with open(os.path.join(where, "INFO_UF2.TXT"), encoding="utf8", errors="replace") as info:
            said = info.read()
        if not BOOTLOADER.search(said):
            needs_you("This board has another bootloader. Nothing was written to it.")
            sys.exit(said)
        show(f"Writing the {role.name} image to the {role.board} board.")
        # The board resets before the copy is acknowledged, which macOS reports as an error.
        with contextlib.suppress(OSError):
            shutil.copyfile(role.image, os.path.join(where, "zephyr.uf2"))
        until(lambda: not glob.glob(VOLUMES), 30)
        if number := runs_the_test(role):
            went_well(f"The {role.board} board is the {role.name} now. Leave it connected.")
            return number
        ask = f"The {role.board} board did not start the test. Double tap its reset pad again."


def flash_both():
    """Flashes until two different boards run the test and are both connected."""
    boards = {role: flash(role) for role in (PERIPHERAL, CENTRAL)}
    while True:
        if boards[PERIPHERAL] == boards[CENTRAL]:
            boards[PERIPHERAL] = flash(PERIPHERAL, "Both images went to the same board. Connect the "
                                       "other board too, and double tap the reset pad of that one.")
            continue
        gone = next((role for role, number in boards.items() if not port_of(role, number)), None)
        if gone is None:
            return
        boards[gone] = flash(gone, f"The {gone.board} board is gone. Connect it again, and double tap "
                             "its reset pad.")


def clock(seconds):
    return f"{int(seconds) // 60}:{int(seconds) % 60:02d}"


class Progress:
    """Counts whole blocks, because only those can be compared. One takes 8 s."""

    WARN_S, WARN_AGAIN_S, GIVE_UP_S = 24, 30, 180

    def __init__(self, goal):
        self.goal = goal
        self.done = 0
        self.start_waiting()

    def start_waiting(self):
        self.waits_since = time.monotonic()
        self.warn_at = self.waits_since + self.WARN_S

    def note(self, log):
        done = len(blocks_of(log.usable()))
        if done > self.done:
            self.done = done
            self.start_waiting()

    @property
    def finished(self):
        return self.done >= self.goal

    @property
    def stuck(self):
        return time.monotonic() - self.waits_since > self.GIVE_UP_S

    def line(self, log):
        left = max(0, self.goal - self.done) * len(SETTINGS) * WINDOW_S
        bar = "#" * (30 * min(self.done, self.goal) // self.goal)
        recent = log.usable()[-8:]
        loss = f"{100 - 100 * total(recent, 'arrived'):.1f}% of the last scans missing" if recent else ""
        return (f"[{bar:<30}] {clock(left)} left, ends at "
                f"{time.strftime('%H:%M', time.localtime(time.time() + left))}. {loss}")

    def warn(self, log):
        """Says what is wrong when windows come and no block gets whole."""
        if time.monotonic() < self.warn_at:
            return
        fault = next((w.fault() for w in reversed(log.windows) if w.fault()),
                     "its lines come damaged" if log.damaged else "the link keeps breaking")
        needs_you(f"The test cannot use what it measures now, because {fault}. "
                  "Disconnect both boards, and connect them again.")
        self.warn_at = time.monotonic() + self.WARN_AGAIN_S


def time_of_day():
    return time.strftime("%H:%M:%S")


def collect(raw, goal):
    """
    Reads the central until goal whole blocks are in, through an unplugged cable or a lost link.
    Returns the log, and whether it got there.
    """
    import serial
    log, progress = Log(), Progress(goal)
    told_half = False

    def keep(text):
        line = f"{time_of_day()} {text}"
        raw.write(line + "\n")
        log.read(line)

    while not progress.finished and not progress.stuck:
        port = wait(lambda: progress.stuck or port_of(CENTRAL),
                    "The second board is not on USB. Connect it.")
        if progress.stuck:
            break
        heard = time.monotonic()
        try:
            with open_port(port.device) as console:
                keep(CONSOLE_OPENED)
                lines = lines_of(console)
                while not progress.finished and not progress.stuck:
                    text = next(lines) or ""
                    if text and "udc" not in text:
                        keep(text)
                    if IS_WINDOW in text:
                        heard = time.monotonic()
                        progress.note(log)
                        print(f"\r\033[K{progress.line(log)}", end="", flush=True)
                        progress.warn(log)
                    if time.monotonic() - heard > 30:
                        needs_you("The two boards do not hear each other. Check that both have power.")
                        heard = time.monotonic()
                    if not told_half and progress.done >= goal / 2:
                        told_half = True
                        speak("The link test is half done.")
        except (serial.SerialException, OSError):
            time.sleep(1)
    print()
    return log, progress.finished


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

def cmd_run(args):
    for role in (PERIPHERAL, CENTRAL):
        if not args.no_flash and not os.path.isfile(role.image):
            sys.exit(f"Build the {role.name} image first (README.md). There is no {role.image}")
    os.makedirs(args.out, exist_ok=True)
    name = os.path.join(args.out, time.strftime("%Y-%m-%d-%H%M%S"))
    if not args.no_flash:
        flash_both()
    went_well(f"The test runs now, for about {args.minutes:g} minutes. Leave both boards alone.")
    with open(name + ".log", "w", encoding="utf8", buffering=1) as raw:
        log, finished = collect(raw, max(1, round(args.minutes * 60 / WINDOW_S / len(SETTINGS))))
    lines = report(log)
    with open(name + ".md", "w", encoding="utf8") as out:
        out.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    show(f"Saved {name}.log and {name}.md")
    if not finished:
        needs_you("The link test stopped early, because it could not measure. "
                  "Leave both boards connected, and read the report.")
        sys.exit(1)
    sound("Glass", 3)
    speak("The link test is finished. You can disconnect both boards.")


def cmd_report(args):
    log = Log()
    with open(args.file, encoding="utf8", errors="replace") as raw:
        for line in raw:
            log.read(line)
    print("\n".join(report(log)))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    commands = parser.add_subparsers(required=True)
    run = commands.add_parser("run", help="flash both boards and run the test")
    run.add_argument("--minutes", type=float, default=10)
    run.add_argument("--no-flash", action="store_true", help="both boards have the images already")
    run.add_argument("--out", default=RESULTS)
    run.set_defaults(call=cmd_run)
    again = commands.add_parser("report", help="print the report of a log again")
    again.add_argument("file")
    again.set_defaults(call=cmd_report)
    args = parser.parse_args()
    args.call(args)


if __name__ == "__main__":
    main()
