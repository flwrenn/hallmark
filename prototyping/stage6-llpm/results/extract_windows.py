#!/usr/bin/env python3
"""Rebuild the per-window table from the measurement output kept in this folder.

    python3 extract_windows.py transcript-windows-2026-11-28.txt > windows-2026-11-28.csv

The transcript holds stage6.py's printed output for runs whose JSON files were
lost. It has one line per window, so the per-channel event counts and the
latency of each ping are not in it.
"""

import csv
import re
import sys

RUN = re.compile(
    r"run (?P<run>\d+): interval (?P<interval_us>[\d.?]+) us over (?P<events>\d+) events, "
    r"(?:delivered (?P<received>\d+)/(?P<expected>\d+) \([\d.]+%\)|INCOMPLETE: (?P<partial>\d+) packets)"
    r".*?crc_err (?P<crc_err>\d+), rx_timeout (?P<rx_timeout>\d+), nak (?P<nak>\d+)\), "
    r"max gap (?P<max_gap_us>\d+) us, rssi (?P<rssi>-?\d+|\?) dBm, gaps by ms \[(?P<gaps>[\d, ]+)\]"
    r"(?P<notes>.*)")
# The printed line of these four windows says "delivered", but the link dropped or the window
# timed out before its last packet. That note was printed on a line the command's grep
# removed, and is known from the JSON these runs had before it was deleted.
ENDED_EARLY = ("5m-obstructed", "5m-obstructed-avoid24-33")
FIELDS = ["utc", "label", "interval_request_us", "tx_dbm", "avoid", "run", "interval_us", "events",
          "received", "expected", "crc_err", "rx_timeout", "nak", "max_gap_us", "rssi", "gaps",
          "notes"]


def blocks(text):
    for block in text.split("===== position ")[1:]:
        head, _, body = block.partition("\n")
        utc = re.search(r"updated (\S+)", head).group(1)
        yield utc, body


def rows(text):
    """One row per window.

    A block may run several measurements. Each ends at its raw: line, or, in a
    block whose output was filtered down to the table rows, at its Packet
    delivery row. A block that mixed the two would mislabel windows; this
    transcript has none.
    """
    for utc, body in blocks(text):
        labels = re.findall(r"measure --label (\S+)", body)
        label, interval, avoid, tx = (labels.pop(0) if labels else ""), "", "", ""
        for line in body.splitlines():
            line = line.strip()
            if line.startswith("raw:") or line.startswith("| Packet delivery") and "raw:" not in body:
                label = labels.pop(0) if labels else ""
            mask = re.match(r"data channel mask \w+(?:, avoiding (\S+))?", line)
            if mask:
                avoid = mask.group(1) or ""
            asked = re.match(r"(\d+) us requested:", line)
            if asked:
                interval = asked.group(1)
                power = re.search(r"central tx (\d+) dBm", line)
                tx = power.group(1) if power else ("8" if label.startswith("p8") else "0")
            m = RUN.match(line)
            if m and label:
                d = m.groupdict()
                yield {"utc": utc, "label": label, "interval_request_us": interval, "tx_dbm": tx,
                       "avoid": avoid.replace(",", " "), "run": d["run"],
                       "interval_us": d["interval_us"], "events": d["events"],
                       "received": d["received"] or d["partial"], "expected": d["expected"] or "",
                       "crc_err": d["crc_err"], "rx_timeout": d["rx_timeout"], "nak": d["nak"],
                       "max_gap_us": d["max_gap_us"], "rssi": d["rssi"],
                       "gaps": d["gaps"].replace(",", ""),
                       "notes": "ended early" if label in ENDED_EARLY else d["notes"].strip("; ")}


def main():
    writer = csv.DictWriter(sys.stdout, FIELDS, lineterminator="\n")
    writer.writeheader()
    with open(sys.argv[1]) as f:
        writer.writerows(rows(f.read()))


if __name__ == "__main__":
    main()
