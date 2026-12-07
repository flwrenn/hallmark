#!/usr/bin/env python3
"""Flash the stage3-uart app and measure packet loss on the inter-half UART.

Needs pyserial; the NCS venv has it:
    ~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py boards
    ~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py flash central
    ~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py measure --label trrs-1m
Board discovery and flashing come from the Stage 6 script next door, which
handles any app that answers INFO and the 'b' bootloader command.
README.md next to this file maps the measurement to the Stage 3 row.
"""

import argparse
import json
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "stage6-llpm"))
import stage6  # noqa: E402

REPO = os.path.dirname(os.path.dirname(HERE))
IMAGES = {
    role: os.path.join(REPO, "build", f"stage3-{role}", "stage3-uart", "zephyr", "zephyr.uf2")
    for role in ("central", "peripheral")
}
APP = "stage3-uart"
DEFAULT_OUT = os.path.join(HERE, "results")
# The central waits up to 2 s past the window for its last tick.
RUN_REPLY_MARGIN_S = 5
LOSS_PASS = 0.0001
LOSS_FAIL = 0.001


def summarize(run):
    """Derived figures of one RUN reply.

    lost counts the window's ticks that did not arrive intact: dropped on
    the wire, rejected by the parser, or never sent. A packet whose leading
    sync byte broke usually never reaches the parser as a candidate, so it
    can show up only as lost. A window is complete when its last tick, or a later one,
    closed it before the central gave up.
    """
    lost = run["packets"] - run["received"]
    complete = not run["timed_out"] and run["received"] > 0
    problems = []
    if run["timed_out"]:
        problems.append("window timed out")
    if run["mismatched"]:
        problems.append(f"{run['mismatched']} packets passed the CRC with a broken pattern")
    if run["out_of_order"]:
        problems.append(f"{run['out_of_order']} packets repeated or went back in tick order")
    if run["rx_errors"]:
        problems.append(f"{run['rx_errors']} UART line errors")
    restart_failed = run.get("rx_restart_failed", 0)
    if restart_failed:
        problems.append(f"UART RX restart refused ({restart_failed} total, reception is off)")
    if complete and run["src_skipped"]:
        problems.append(f"the sender skipped {run['src_skipped']} ticks itself")
    if complete and run["close_tick"] != run["first_tick"] + run["packets"] - 1:
        problems.append("the last tick was lost, so the skip count may include later ticks")
    return {
        "complete": complete,
        "lost": lost,
        "loss": lost / run["packets"],
        "problems": problems,
    }


def describe(run):
    s = summarize(run)
    if not s["complete"]:
        return (f"INCOMPLETE: {run['received']} of {run['packets']} packets arrived before the "
                f"window ended early" + "".join(f"; {p}" for p in s["problems"]))
    return (f"received {run['received']}/{run['packets']}, lost {s['lost']} "
            f"({100 * s['loss']:.4f}%), rejected {run['rejected']}, "
            f"max gap {run['max_gap_us']} us" + "".join(f"; {p}" for p in s["problems"]))


def grade_runs(runs):
    """The Stage 3 packet loss row, graded on the worst window.

    A window that did not run to its end fails outright; its packet count
    is not a rate.
    """
    sums = [summarize(r) for r in runs]
    done = [(r, s) for r, s in zip(runs, sums) if s["complete"]]
    measured = "no window ran to its end"
    worst = None
    if done:
        packets = sum(r["packets"] for r, _ in done)
        lost = sum(s["lost"] for _, s in done)
        rejected = sum(r["rejected"] for r, _ in done)
        mismatched = sum(r["mismatched"] for r, _ in done)
        worst = max(s["loss"] for _, s in done)
        measured = (f"{lost}/{packets} ({100 * lost / packets:.4f}%), worst run "
                    f"{100 * worst:.4f}%, {rejected} rejected, {mismatched} CRC false passes")
    if len(done) < len(runs):
        result = "FAIL"
        measured += f"; {len(runs) - len(done)} of {len(runs)} windows ended early"
    else:
        result = stage6.grade(worst, lambda v: v < LOSS_PASS, lambda v: v > LOSS_FAIL)
    if any(s["problems"] for s in sums):
        result += " (see run notes)"
    return [stage6.Row("Packet loss", measured, "<0.01%", ">0.1%", result)]


def is_central(info):
    return info.get("app") == APP and info.get("role") == "central"


def find_central(requested):
    if requested:
        return requested
    matches = [port for port in stage6.zephyr_ports() if is_central(stage6.try_info(port) or {})]
    if len(matches) != 1:
        sys.exit(f"need exactly one {APP} central on USB, found {matches}; pass --port")
    return matches[0]


def run_window(board, packets):
    reply = board.ask(f"run {packets}", "RUN", timeout=packets / 1000 + RUN_REPLY_MARGIN_S)
    return {k: int(v) for k, v in reply.items()}


def report(args, info, runs):
    if not runs:
        return
    os.makedirs(args.out, exist_ok=True)
    path = os.path.join(args.out, f"{args.label}-{time.strftime('%Y%m%d-%H%M%S')}.json")
    with open(path, "w") as f:
        json.dump({"label": args.label, "packets": args.packets, "runs_requested": args.runs,
                   "info": info, "runs": runs}, f, indent=1)
    print(f"\nraw: {path}")
    rows = grade_runs(runs)
    if len(runs) < args.runs:
        for row in rows:
            row.result += f" (stopped after {len(runs)} of {args.runs} windows)"
    stage6.print_table(rows)


def cmd_flash(args):
    args.uf2 = args.uf2 or IMAGES[args.image]
    stage6.cmd_flash(args)


def cmd_measure(args):
    board = stage6.Board(find_central(args.port))
    runs = []
    info = {}
    try:
        info = board.info()
        print(f"central: {info}")
        if info.get("transport_err") != "0":
            sys.exit(f"the central's transport did not start: {info}")
        for i in range(args.runs):
            run = run_window(board, args.packets)
            runs.append(run)
            print(f"  run {i + 1}: {describe(run)}")
    finally:
        board.close()
        report(args, info, runs)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="command", required=True)

    sub.add_parser("boards", help="list the boards on USB").set_defaults(func=stage6.cmd_boards)

    flash = sub.add_parser("flash", help="flash one role and check that it answers")
    flash.add_argument("image", choices=list(IMAGES))
    flash.add_argument("--port", help="board to reboot into the bootloader; default: the only one")
    flash.add_argument("--uf2", help="image file; default: the build directory in README.md")
    flash.set_defaults(func=cmd_flash)

    measure = sub.add_parser("measure", help="count packet loss from the central")
    measure.add_argument("--port", help="the central's serial port; default: found by app and role")
    measure.add_argument("--label", default="bench", help="names the output file, such as trrs-1m")
    measure.add_argument("--packets", type=int, default=100000, help="packets per window")
    measure.add_argument("--runs", type=int, default=3, help="windows")
    measure.add_argument("--out", default=DEFAULT_OUT, help=f"output directory ({DEFAULT_OUT})")
    measure.set_defaults(func=cmd_measure)

    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
