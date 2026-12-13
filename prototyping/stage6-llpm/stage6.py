#!/usr/bin/env python3
"""Check boards, flash the stage6-llpm app, and measure the LLPM link.

Needs pyserial; the NCS venv has it:
    ~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py boards
    ~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py flash central
    ~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py measure --label 1m
README.md next to this file maps each measurement to a Stage 6 row.
"""

import argparse
import glob
import json
import os
import shutil
import statistics
import sys
import time
from dataclasses import dataclass

import serial
from serial.tools import list_ports

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
IMAGES = {
    "central": os.path.join(REPO, "build", "stage6-central", "stage6-llpm", "zephyr", "zephyr.uf2"),
    "peripheral": os.path.join(REPO, "build", "stage6-peripheral", "stage6-llpm", "zephyr",
                               "zephyr.uf2"),
    "heartbeat": os.path.join(REPO, "build", "heartbeat", "firmware", "zephyr", "zephyr.uf2"),
}
# Next to the instrument and not under the ignored tmp/, so that new run output shows in
# git status until it is committed. Ignored files vanish with a removed worktree.
DEFAULT_OUT = os.path.join(HERE, "results")
VOLUME_GLOB = "/Volumes/NICENANO*"
ZEPHYR_USB_VID = 0x2FE3
DATA_CHANNELS = 37
MIN_CHANNELS = 10
# On a dying link the central can sit in the stack's 30 s GATT timeout before it answers.
RUN_REPLY_MARGIN_S = 50
LLPM_US = 1000
STANDARD_US = 7500
# The host stack reports the 1 ms LLPM interval as the vendor code 0x0D01 in 1.25 ms units.
LLPM_REPORTED_US = 0x0D01 * 1250
PHY_NAMES = {"1": "1M", "2": "2M", "4": "Coded"}


@dataclass
class Row:
    metric: str
    measured: str
    pass_if: str
    fail_if: str
    result: str


def parse_fields(line):
    return dict(part.split("=", 1) for part in line.split(",")[1:] if "=" in part)


class Board:
    def __init__(self, port):
        self.port = port
        # Firmware that never reads its port, such as the heartbeat, would block a write forever.
        self.serial = serial.Serial(port, 115200, timeout=0.5, write_timeout=1)
        self.serial.dtr = True
        self.send("")
        time.sleep(0.3)
        self.serial.reset_input_buffer()

    def close(self):
        self.serial.close()

    def send(self, line):
        """No flush(): it waits without a timeout on firmware that never reads its port."""
        self.serial.write((line + "\n").encode())

    def read_line(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            line = self.serial.readline().decode(errors="replace").strip()
            if line:
                return line
        raise TimeoutError(f"no reply from {self.port} within {timeout}s")

    def ask(self, command, tag, timeout=5):
        """Sends command and returns the fields of the reply line that starts with tag."""
        self.send(command)
        while True:
            line = self.read_line(timeout)
            if line.startswith("ERR,"):
                raise RuntimeError(f"{command!r}: {line}")
            if line.startswith(tag + ","):
                return parse_fields(line)

    def info(self):
        return self.ask("info", "INFO")

    def run(self, packets, adaptive=False):
        """Read one stream window, including repeated MAP lines for adaptive runs."""
        command = "adaptive" if adaptive else "run"
        self.send(f"{command} {packets}")
        return self.read_run(packets, adaptive=adaptive)

    def read_run(self, packets, adaptive=False, dual=False):
        parts = {}
        maps = []
        margin = RUN_REPLY_MARGIN_S * (2 if dual else 1)
        while True:
            line = self.read_line(packets / 1000 + margin)
            tag = line.split(",", 1)[0]
            if tag == "ERR":
                raise RuntimeError(line)
            if tag == "MAP":
                maps.append({k: v if k == "mask" else int(v)
                             for k, v in parse_fields(line).items()})
                continue
            if tag != "RUN":
                if tag == "LINK" and "LINK" in parts:
                    raise RuntimeError("missing RUN before next LINK")
                parts[tag] = parse_fields(line)
                continue
            run = {k: int(v) for k, v in parse_fields(line).items()}
            if dual:
                link = parts.get("LINK", {})
                if not link.get("peer") or run["expected"] != packets:
                    raise RuntimeError("missing peer or wrong dual window length")
                run["peer"] = link["peer"]
                for key in ("handle", "interval_err", "start_seq", "finished"):
                    run[key] = int(link[key])
            gaps, channels, misses = (parts.get(t, {}) for t in ("GAPS", "CHANNELS", "MISSES"))
            run["gaps_ms"] = [int(gaps[f"ms{i}"]) for i in range(len(gaps))]
            pairs = [channels[f"c{i}"].split("/") for i in range(len(channels))]
            run["channel_missed"] = [int(missed) for missed, _ in pairs]
            run["channel_events"] = [int(events) for _, events in pairs]
            run["missed"] = int(misses["n"])
            run["miss_at"] = [int(misses[f"m{i}"]) for i in range(len(misses) - 1)]
            if adaptive:
                if "ADAPT" not in parts:
                    raise RuntimeError("adaptive run missing channel map summary")
                run["adaptation"] = {k: int(v) for k, v in parts["ADAPT"].items()}
                run["maps"] = maps
            return run


def zephyr_ports():
    return {p.device: p for p in list_ports.comports() if p.vid == ZEPHYR_USB_VID}


def volumes():
    return sorted(glob.glob(VOLUME_GLOB))


def wait_for(pred, timeout, what):
    end = time.time() + timeout
    while time.time() < end:
        result = pred()
        if result:
            return result
        time.sleep(0.25)
    sys.exit(f"timeout waiting for {what}")


def try_info(port):
    """The INFO fields of a stage6-llpm board, or None for any other firmware."""
    try:
        board = Board(port)
    except serial.SerialTimeoutException:
        return None
    except serial.SerialException as e:
        return {"error": str(e)}
    try:
        return board.info()
    except (TimeoutError, RuntimeError, serial.SerialTimeoutException):
        return None
    finally:
        board.close()


def find_port(role, requested):
    if requested:
        return requested
    matches = [port for port in zephyr_ports()
               if (try_info(port) or {}).get("role") == role]
    if len(matches) != 1:
        sys.exit(f"need exactly one {role} on USB, found {matches}; pass --port")
    return matches[0]


def cmd_boards(args):
    for volume in volumes():
        print(f"{volume} (UF2 bootloader):")
        with open(os.path.join(volume, "INFO_UF2.TXT")) as f:
            print("  " + f.read().strip().replace("\n", "\n  "))
    for port, p in sorted(zephyr_ports().items()):
        print(f"{port}  usb serial {p.serial_number}  {try_info(port) or 'not stage6-llpm'}")
    if not volumes() and not zephyr_ports():
        print("no board found")


def enter_bootloader(port, attempts=5):
    """Reboots the app on port into the UF2 bootloader with its 'b' command.

    After a software reboot the bootloader waits 3 s for USB to enumerate, then
    starts the app again, so a slow host needs another try. Board() waits for
    the app's console to settle; a 'b' sent right on open can be lost.
    """
    for attempt in range(1, attempts + 1):
        board = Board(port)
        board.send("b")
        try:
            board.close()
        except OSError:
            pass
        print(f"sent 'b' to {port} (attempt {attempt})")
        end = time.time() + 8
        while time.time() < end:
            if volumes():
                return True
            time.sleep(0.25)
        if port not in zephyr_ports():
            break
    return False


def copy_uf2(uf2, before):
    """Copies uf2 to the one mounted bootloader and returns the serial port it comes back on."""
    mounted = volumes()
    if len(mounted) != 1:
        sys.exit(f"need exactly one board in the bootloader, found {mounted}")
    with open(os.path.join(mounted[0], "INFO_UF2.TXT")) as f:
        uf2_info = f.read()
    print(uf2_info.strip())
    if "6.1.1" not in uf2_info:
        sys.exit("bootloader is not built for S140 6.1.1; the image would not boot")
    try:
        shutil.copyfile(uf2, os.path.join(mounted[0], "zephyr.uf2"))
    except OSError as e:
        print(f"copy ended with {e!r}; expected once the board resets")
    wait_for(lambda: not volumes(), 30, "the bootloader to exit")
    new = wait_for(lambda: sorted(set(zephyr_ports()) - before), 30,
                   "the app's serial port. A board with no 32 kHz crystal stops here: "
                   "flash the image built with -DCONFIG_CLOCK_CONTROL_NRF_K32SRC_RC=y")
    time.sleep(1)
    return new[0]


def wait_heartbeat(port, timeout=20):
    """The heartbeat firmware logs a Heartbeat line every 5 s, the first after about 6 s."""
    end = time.time() + timeout
    with serial.Serial(port, 115200, timeout=0.5) as s:
        s.dtr = True
        while time.time() < end:
            line = s.readline().decode(errors="replace").strip()
            if line:
                print(f"  {line}")
            if "Heartbeat" in line:
                return True
    return False


def cmd_flash(args):
    uf2 = args.uf2 or IMAGES[args.image]
    if not os.path.isfile(uf2):
        sys.exit(f"{uf2} missing; build first (see README.md)")
    before = set(zephyr_ports())
    if volumes() and args.port:
        sys.exit(f"{volumes()[0]} is already in the bootloader and would get the image, not "
                 f"{args.port}; drop --port to flash it, or reset that board first")
    if not volumes():
        if not args.port and len(before) != 1:
            sys.exit(f"several boards on USB ({sorted(before)}); pass --port for the one to flash")
        port = args.port or next(iter(before))
        before.discard(port)
        if not enter_bootloader(port):
            print("the software reboot did not reach the bootloader; double-tap RST")
            wait_for(volumes, 60, "the NICENANO drive")
        time.sleep(1)
    port = copy_uf2(uf2, before)
    usb_serial = zephyr_ports()[port].serial_number
    if args.image == "heartbeat":
        ok = wait_heartbeat(port)
        print(f"{'PASS' if ok else 'FAIL'}: heartbeat on {port}, usb serial {usb_serial}")
        sys.exit(0 if ok else 1)
    info = try_info(port)
    if not info or info.get("role") != args.image:
        sys.exit(f"{port} does not answer as {args.image}: {info}")
    print(f"flashed {args.image} on {port}, usb serial {usb_serial}: {info}")


def grade(value, pass_ok, fail_bad):
    if pass_ok(value):
        return "PASS"
    if fail_bad(value):
        return "FAIL"
    return "between"


def summarize(run):
    """Derived figures of one RUN reply.

    The event counter includes skipped slots. For dual windows, use the
    observed spacing between reports and keep the counter interval too. A window
    is complete when it ran to its last tick on a link that stayed up; only
    then is delivery, the share of the peripheral's 1 ms ticks that arrived, a
    rate over the whole window. intact is the share of reported connection
    events with no CRC error and no receive timeout.
    """
    events = run["events"]
    scheduled = run["event_span_us"] / events if events else None
    interval = scheduled
    if "pair_complete" in run:
        gaps = run["reports"] - 1
        interval = run["event_span_us"] / gaps if gaps > 0 else None
    lost = run["expected"] - run["received"]
    complete = bool(run["connected"]) and not run["timed_out"] and run["received"] > 0
    problems = []
    if not run.get("pair_complete", True):
        complete = False
        problems.append("incomplete pair")
    if run.get("interval_err"):
        problems.append(f"1 ms request failed ({run['interval_err']})")
    if run["timed_out"]:
        problems.append("window timed out")
    if not run["connected"]:
        problems.append("link dropped")
    if "adaptation" in run:
        adaptation = run["adaptation"]
        if not adaptation["decisions"] or not run["reports"]:
            problems.append("no channel decision with QoS reports")
        if adaptation["errors"]:
            problems.append(f"failed map updates: {adaptation['errors']}")
        if adaptation["restore_err"]:
            problems.append(f"all-channel restore failed ({adaptation['restore_err']})")
    if run["stray"]:
        problems.append(f"{run['stray']} stray packets")
    if events and run["reports"] != events + 1:
        problems.append(f"{events + 1 - run['reports']} event reports missing")
    if complete and lost > run["src_dropped"]:
        problems.append(f"{lost - run['src_dropped']} packets lost that the sender did not skip")
    if complete and lost < run["src_dropped"]:
        problems.append("the sender's skip count runs past the window, so it bounds the loss "
                        "without matching it")
    return {
        "interval_us": interval,
        "scheduled_interval_us": scheduled,
        "complete": complete,
        "delivery": run["received"] / run["expected"],
        "lost": lost,
        "intact": 1 - run["missed"] / run["reports"] if run["reports"] else None,
        "problems": problems,
    }


def describe(run):
    s = summarize(run)
    interval = f"{s['interval_us']:.1f}" if s["interval_us"] else "?"
    timing = f"interval {interval} us over {run['events']} events"
    if "pair_complete" in run:
        scheduled = f"{s['scheduled_interval_us']:.1f}" if s["scheduled_interval_us"] else "?"
        timing = (f"report spacing {interval} us over {run['reports']} reports, "
                  f"scheduled {scheduled} us")
    intact = f"{100 * s['intact']:.3f}%" if s["intact"] is not None else "?"
    if s["complete"]:
        delivered = f"delivered {run['received']}/{run['expected']} ({100 * s['delivery']:.3f}%)"
    elif "pair_complete" in run:
        delivered = f"INCOMPLETE PAIR: {run['received']} packets arrived on this link"
    else:
        delivered = f"INCOMPLETE: {run['received']} packets arrived before the window ended early"
    text = (f"{timing}, {delivered}, "
            f"events intact {intact} (crc_err {run['crc_err']}, rx_timeout {run['rx_timeout']}, "
            f"nak {run['nak']}), max gap {run['max_gap_us']} us, "
            f"rssi {'?' if run['rssi_err'] else run['rssi']} dBm, "
            f"gaps by ms {run['gaps_ms']}")
    if "adaptation" in run:
        adaptation = run["adaptation"]
        text += (f", {adaptation['changes']} map changes in "
                 f"{adaptation['decisions']} decisions")
    if any(run["channel_missed"]):
        steps = [b - a for a, b in zip(run["miss_at"], run["miss_at"][1:])]
        text += (f"\n    missed events by data channel 0-36: {run['channel_missed']}"
                 f"\n    events between the first misses: {steps}")
    return text + "".join(f"; {p}" for p in s["problems"])


def grade_runs(runs):
    """The two Stage 6 rows a set of 1 ms runs answers, graded on the worst run.

    A window that the link did not carry to its end fails delivery outright.
    Its packet count is not a rate, so it stays out of the percentage.
    """
    sums = [summarize(r) for r in runs]
    intervals = [s["interval_us"] for r, s in zip(runs, sums)
                 if s["interval_us"] and r.get("pair_complete", True)]
    dual = "pair_complete" in runs[0]
    metric = "Observed report spacing" if dual else "Connection interval"
    fail_us = 0.99 * STANDARD_US
    fail_if = f"At least {fail_us:.0f} us" if dual else "Falls back to 7.5ms"
    rows = []
    if len(intervals) == len(runs):
        far = max(intervals, key=lambda v: abs(v - LLPM_US))
        unit = "us" if dual else "us per event"
        rows.append(Row(metric,
                        f"{statistics.mean(intervals):.1f} {unit} (worst run {far:.1f})",
                        "1ms", fail_if,
                        grade(far, lambda v: abs(v - LLPM_US) <= 0.01 * LLPM_US,
                              lambda v: v >= fail_us)))
    else:
        missing = ("incomplete pair" if any(not r.get("pair_complete", True) for r in runs)
                   else "no connection events counted")
        rows.append(Row(metric, missing, "1ms", fail_if, "inconclusive"))
    done = [r for r, s in zip(runs, sums) if s["complete"]]
    measured = "no complete pair" if dual else "no window ran to its end"
    if done:
        packets = sum(r["expected"] for r in done)
        received = sum(r["received"] for r in done)
        worst = min(r["received"] / r["expected"] for r in done)
        measured = (f"{received}/{packets} ({100 * received / packets:.3f}%), "
                    f"worst run {100 * worst:.3f}%")
    if len(done) < len(runs):
        result = "FAIL"
        outcome = "pairs incomplete" if dual else "windows ended early"
        measured += f"; {len(runs) - len(done)} of {len(runs)} {outcome}"
    else:
        result = grade(worst, lambda v: v > 0.999, lambda v: v < 0.99)
    rows.append(Row("Packet delivery", measured, ">99.9%", "<99%", result))
    if any(s["problems"] for s in sums):
        for row in rows:
            row.result += " (see run notes)"
    return rows


def print_table(rows):
    print("\n| Metric | Measured | Pass | Fail | Result |")
    print("|---|---|---|---|---|")
    for r in rows:
        print(f"| {r.metric} | {r.measured} | {r.pass_if} | {r.fail_if} | {r.result} |")


def wait_ready(board, timeout):
    end = time.time() + timeout
    while True:
        info = board.info()
        if info.get("ready") == "1":
            return info
        if time.time() > end:
            sys.exit(f"central is not connected and ready after {timeout}s: {info}")
        time.sleep(0.5)


def describe_link(info):
    reported = int(info["reported_interval_us"])
    code = "the LLPM 1 ms code" if reported == LLPM_REPORTED_US else f"{reported} us"
    return (f"host reports {code}, PHY tx {PHY_NAMES.get(info['tx_phy'], info['tx_phy'])} "
            f"rx {PHY_NAMES.get(info['rx_phy'], info['rx_phy'])}, security {info['security']}, "
            f"central tx {info['tx_dbm']} dBm, lfclk {info['lfclk']}, "
            f"connects {info['connects']}")


def channel_mask(avoid):
    """The chmap mask that leaves out the channels in avoid, such as '24-33' or '3,27-30'."""
    mask = (1 << DATA_CHANNELS) - 1
    for part in filter(None, avoid.split(",")):
        first, _, last = part.partition("-")
        for channel in range(int(first), int(last or first) + 1):
            mask &= ~(1 << channel)
    return mask


def adapted_avoid(runs, threshold):
    """Channels a link should leave out, judged from runs on the full hop set.

    Leaves out every channel that missed more than threshold of its events,
    worst first, but keeps MIN_CHANNELS in use.
    """
    missed = [sum(r["channel_missed"][c] for r in runs) for c in range(DATA_CHANNELS)]
    events = [sum(r["channel_events"][c] for r in runs) for c in range(DATA_CHANNELS)]
    rate = {c: missed[c] / events[c] for c in range(DATA_CHANNELS) if events[c]}
    worst_first = sorted((c for c in rate if rate[c] > threshold), key=rate.get, reverse=True)
    return ",".join(str(c) for c in sorted(worst_first[:DATA_CHANNELS - MIN_CHANNELS]))


def set_channels(board, avoid):
    mask = board.ask(f"chmap {channel_mask(avoid):x}", "CHMAP")["mask"]
    print(f"\ndata channel mask {mask}" + (f", avoiding {avoid}" if avoid else ", all 37"))
    time.sleep(1)


def measure_at(board, args, interval_us, record, avoid=None):
    """Latency pings, then the stream windows, at one connection interval.

    The windows join record as they arrive, so a measurement that stops
    part-way keeps the ones it has. avoid names the channels an --adapt pass
    left out.
    """
    board.ask(f"interval {interval_us}", "INTERVAL", timeout=10)
    time.sleep(0.5)
    info = wait_ready(board, 10)
    print(f"\n{interval_us} us requested: {describe_link(info)}")
    latency = board.ask(f"latency {args.pings}", "LATENCY", timeout=args.pings * 0.6 + 5)
    print(f"  latency (half round trip) over {latency['answered']}/{latency['n']} pings: "
          f"min {latency['min_us']} mean {latency['mean_us']} max {latency['max_us']} us")
    runs = []
    record.append({"interval_us": interval_us, "info": info, "latency": latency, "runs": runs})
    if avoid is not None:
        record[-1]["avoid"] = avoid
    modes = ("baseline", "adaptive") if args.interleave else ("",)
    for i in range(args.runs):
        for mode in (reversed(modes) if i % 2 else modes):
            run = board.run(args.packets, adaptive=mode == "adaptive")
            if mode:
                run["mode"] = mode
            runs.append(run)
            print(f"  {mode + ' ' if mode else ''}run {i + 1}: {describe(run)}")
            if mode == "adaptive" and run["adaptation"]["restore_err"]:
                sys.exit("Channel reset failed. Restore all 37 channels before continuing.")
            if not run["connected"]:
                wait_ready(board, args.wait)
    return runs


def measure_dual(board, args, record):
    """Keep the two replies together, even if the second one never arrives."""
    runs = []
    measurement = {"requested_interval_us": LLPM_US, "dual": True, "runs": runs, "info": []}
    record.append(measurement)
    for number in range(1, args.runs + 1):
        info = wait_ready(board, args.wait)
        if info.get("links") != "2" or info.get("tx_dbm") != "8":
            sys.exit("Dual measurement requires the +8 dBm two-link central image.")
        peers = {info.get("peer"), info.get("second_peer")}
        if None in peers or len(peers) != 2:
            sys.exit(f"Expected two distinct peripheral addresses: {info}")
        measurement["info"].append(info)
        board.send(f"dual {args.packets}")
        pair = []
        for _ in range(2):
            run = board.read_run(args.packets, dual=True)
            run.update(pair=number, pair_complete=False, delivery=None)
            timing = summarize(run)
            run["interval_us"] = timing["interval_us"]
            run["scheduled_interval_us"] = timing["scheduled_interval_us"]
            runs.append(run)
            pair.append(run)
        if {r["peer"] for r in pair} != peers or pair[0]["handle"] == pair[1]["handle"]:
            sys.exit("Dual reply does not identify both connected peripherals.")
        complete = all(r["finished"] and r["connected"] and not r["timed_out"]
                       and r["received"] for r in pair)
        for run in pair:
            run["pair_complete"] = complete
            if complete:
                run["delivery"] = summarize(run)["delivery"]
            print(f"  pair {number}, {run['peer']}: {describe(run)}")


def report(args, record):
    """Writes the windows measured so far and grades the 1 ms ones.

    Also runs when the measurement stopped part-way, such as on a link that
    did not come back. The file then holds fewer windows than runs_requested,
    and each graded row says how many it had.
    """
    if not record:
        return
    os.makedirs(args.out, exist_ok=True)
    path = os.path.join(args.out, f"{args.label}-{time.strftime('%Y%m%d-%H%M%S')}.json")
    with open(path, "w") as f:
        json.dump({"label": args.label, "packets": args.packets, "runs_requested": args.runs,
                   "avoid": args.avoid, "measurements": record}, f, indent=1)
    print(f"\nraw: {path}")
    for measurement in record:
        runs = measurement["runs"]
        if not runs or (not measurement.get("dual") and measurement["interval_us"] != LLPM_US):
            continue
        if "avoid" in measurement:
            print(f"\nwith the worst channels left out ({measurement['avoid']}):")
        groups = {}
        for run in runs:
            groups.setdefault(run.get("peer", run.get("mode")), []).append(run)
        for mode, group in groups.items():
            if mode:
                print(f"\n{mode} windows:")
            rows = grade_runs(group)
            if len(group) < args.runs:
                for row in rows:
                    row.result += f" (stopped after {len(group)} of {args.runs} windows)"
            print_table(rows)


def cmd_measure(args):
    board = Board(find_port("central", args.port))
    record = []
    try:
        if args.dual:
            measure_dual(board, args, record)
            return
        if wait_ready(board, args.wait).get("links") == "2":
            sys.exit("Use --dual with the two-link central image.")
        set_channels(board, args.avoid)
        runs = measure_at(board, args, LLPM_US, record)
        if args.adapt:
            avoid = adapted_avoid(runs, args.adapt_threshold)
            set_channels(board, avoid)
            measure_at(board, args, LLPM_US, record, avoid or "none")
            set_channels(board, args.avoid)
        if args.control:
            print("\ncontrol: the same stream at the shortest standard interval")
            measure_at(board, args, STANDARD_US, record)
            board.ask(f"interval {LLPM_US}", "INTERVAL", timeout=10)
    finally:
        board.close()
        report(args, record)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="command", required=True)

    sub.add_parser("boards", help="list the boards on USB").set_defaults(func=cmd_boards)

    flash = sub.add_parser("flash", help="flash one image and check that it runs")
    flash.add_argument("image", choices=list(IMAGES))
    flash.add_argument("--port", help="board to reboot into the bootloader; default: the only one")
    flash.add_argument("--uf2", help="image file; default: the build directory in README.md")
    flash.set_defaults(func=cmd_flash)

    measure = sub.add_parser("measure", help="measure the link from the central")
    measure.add_argument("--port", help="the central's serial port; default: found by role")
    measure.add_argument("--label", default="bench", help="names the output file, such as 1m")
    measure.add_argument("--packets", type=int, default=10000, help="packets per run")
    measure.add_argument("--runs", type=int, default=3, help="stream windows per interval")
    measure.add_argument("--pings", type=int, default=100, help="latency pings per interval")
    measure.add_argument("--wait", type=int, default=30, help="seconds to wait for a connection")
    measure.add_argument("--avoid", default="",
                         help="data channels to leave out of the hop set, such as 24-33")
    measure.add_argument("--dual", action="store_true",
                         help="measure two simultaneous +8 dBm links without latency pings")
    measure.add_argument("--interleave", action="store_true",
                         help="compare all-channel and adaptive 1 ms windows in pairs, "
                              "reversing the order each pair (use an even --runs for balance)")
    measure.add_argument("--adapt", action="store_true",
                         help="then repeat with the channels that missed most left out")
    measure.add_argument("--adapt-threshold", type=float, default=0.01,
                         help="miss rate above which --adapt leaves a channel out (0.01)")
    measure.add_argument("--control", action="store_true",
                         help="repeat at 7.5 ms to show what a fallback looks like")
    measure.add_argument("--out", default=DEFAULT_OUT, help=f"output directory ({DEFAULT_OUT})")
    measure.set_defaults(func=cmd_measure)

    args = ap.parse_args()
    if args.command == "measure" and args.interleave and (args.avoid or args.adapt or args.control):
        measure.error("--interleave cannot be combined with --avoid, --adapt or --control")
    if args.command == "measure" and args.dual:
        if args.interleave or args.avoid or args.adapt or args.control:
            measure.error("--dual requires a dedicated all-channel run")
        if not 10000 <= args.packets <= 3600000 or args.runs < 1:
            measure.error("--dual needs at least one window of 10000 to 3600000 packets per link")
    args.func(args)


if __name__ == "__main__":
    main()
