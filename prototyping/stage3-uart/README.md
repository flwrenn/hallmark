# Stage 3 UART instrument

The [Stage 3](../README.md#stage-3-uart-over-trrs) Zephyr app and host script measure packet loss and UART round trips. The app is a measurement instrument, not keyboard firmware, so it lives outside `firmware/`. It sends and receives through the firmware's own modules: `firmware/src/packet.c` frames each 31-byte packet, and `firmware/src/transport.c` moves it over UART0 at 1 Mbaud with the async UART API and DMA.

The role is fixed per build:

- The peripheral sends one packet per millisecond from power-up, on an absolute schedule. It has no sensors, so the packet's 18 key depths carry a test pattern: the tick number, the count of earlier ticks it could not send, and thirteen check words derived from the two (`src/stage3_pattern.h`). A ping replaces the next stream packet with an echo.
- The central feeds every received byte to the packet parser. On a `run` command it counts a window of consecutive ticks: how many arrived intact, how many candidates the parser rejected, and how many packets passed the CRC with a broken pattern.

## Wiring

UART0 uses the Stage 5 pins on both boards: TX on D1 (P0.06) and RX on D0 (P0.08). Cross the link through the TRRS cable, so each TX reaches the other board's RX, and join the grounds. RX has the internal pull-up, so an unplugged cable idles high.

The UF2 board variant logs over USB CDC ACM and leaves UART0 off; `app.overlay` turns it on at 1 Mbaud. The base (J-Link) variant's console holds UART0 (Stage 5 conflict 2), so build for the UF2 variant.

## Build and flash

Set up the toolchain as in [docs/setup.md](../../docs/setup.md). From the repo root, build one image per role, each in its own directory:

```sh
west build -b supermini_nrf52840/nrf52840/uf2 -d build/stage3-central prototyping/stage3-uart -- -DBOARD_ROOT=$(pwd) -DEXTRA_CONF_FILE=central.conf
west build -b supermini_nrf52840/nrf52840/uf2 -d build/stage3-peripheral prototyping/stage3-uart -- -DBOARD_ROOT=$(pwd) -DEXTRA_CONF_FILE=peripheral.conf
```

A build without a role file stops while it configures.

```sh
~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py boards
~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py flash central --port /dev/cu.usbmodemXXXX
~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py flash peripheral --port /dev/cu.usbmodemYYYY
```

`boards` and `flash` are the Stage 6 script's, pointed at these images; [the Stage 6 README](../stage6-llpm/README.md#build-and-flash) describes the reboot into the bootloader and what to do when it fails.

## Measure packet loss

The peripheral can run from a power bank once flashed. Its LED blinks while it sends. The central's LED is lit while packets arrive.

```sh
~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py measure --label trrs-1m
```

`measure` talks to the central only. It runs three windows of 100,000 packets, about 100 s each, prints each window, writes them to a JSON file in `results/`, and prints the Packet loss row. `--packets`, `--runs`, `--label`, and `--out` change the window length, the window count, and the output file. At 100,000 packets a pass requires fewer than 10 lost packets per window.

Each window reports:

- **Lost.** Ticks in the window that did not arrive intact, whatever the cause: dropped on the wire, rejected by the parser, or never sent. This is the Packet loss row. A window that timed out reads `INCOMPLETE` and fails the row.
- **Rejected.** Complete candidates the parser threw away for a bad CRC or half id, counted while the command ran.
- **CRC false passes.** Packets that passed the CRC with a broken pattern. CRC-16 catches every error of up to 3 bits in a packet; a false pass shows up here.
- **Notes.** UART line errors (overrun, parity, framing, break), refused UART RX restarts, packets that repeated or went back in tick order, and ticks the sender skipped because the previous packet was still on the wire.

The JSON keeps the initial `INFO` reply and each `RUN` reply. Check `runs[].rx_restart_failed` for restart failures recorded by the end of each run, even if the initial `info.rx_restart_failed` is `0`.

Rejected is not a count of damaged packets. One damaged packet can count more than once, because the parser retries from each sync byte inside a rejected candidate. A packet whose leading sync byte broke usually counts zero times, because the parser skips bytes until it sees a sync byte, so that damage can show up only as lost.

A row is graded on the worst window. `between` means above the pass line and below the fail line.

## Measure UART round trips

Use both updated images and the same crossed wiring. Only the central needs USB. Run this separately from `measure` so no echo takes a slot in a packet-loss window.

```sh
~/.ncs/.venv/bin/python prototyping/stage3-uart/stage3.py latency --pings 100 --label trrs-1m
```

Check the matched count, timeouts, send errors, and mismatched replies. The script prints the minimum, mean, and maximum round trip in microseconds for matches only. With no matches it reports no timing. The JSON file in `results/` keeps the initial `INFO` and every `PING` reply. Use `--port` to select the central and `--out` to choose another directory.

For a negative check, power down before disconnecting only the central TX to peripheral RX wire. Power up and repeat with `--pings 3`. Expect three timeouts and no timing even though the normal stream still arrives. Restore the wire with power off, then repeat both measurements.

### What the clock measures

The central reads its 32768 Hz clock just before `transport_send()` and again at entry to the receive callback for the matching decoded echo. The resolution is about 31 us. The interval includes both packet encodes, both UART transfers, receive buffering, both decodes, and the wait for the peripheral's next 1 ms transmit slot. USB commands and printing fall outside it. On paper each 31-byte transfer takes 310 us at 1 Mbaud, or 620 us for both directions before software and scheduling.

Each receive buffer holds one packet. On an aligned stream the driver reports the packet as its last byte lands. After a lost byte the driver waits for the 100 us idle timeout. The 32768 Hz timer checks it about 120 us after the last byte.

Half the round trip is only a one-way estimate under a symmetry assumption. It includes half the peripheral's scheduling wait. The script reports the full round trip and leaves the end-to-end row ungraded. This instrument has no sensor scan. To measure [#28](https://github.com/flwrenn/hallmark/issues/28) from scan to decode, capture a peripheral GPIO edge at scan start and a central GPIO edge on decode with one logic analyzer.

## Check the link with the peripheral off

An unpowered peripheral may hold the central's RX low instead of letting it idle high. The UART reports that as a break, and the transport restarts reception with no delay. Whether the UART then reports a break again on a line that stays low is not known, and nothing here has run on a board. To check, power only the central with the cable in and send `info` twice, a second apart. `rx_errors` rising by thousands, or no reply to `info` at all, means the restarts loop in the UART interrupt, and the transport needs a delay between restarts before the firmware uses it. If `rx_restart_failed` is not 0, the driver refused a restart instead, and reception is off.

## Serial protocol

Commands are lines ending in CR, LF, or CR LF. Replies are lines whose first comma-separated field is a tag. Errors reply `ERR,<reason>`.

| Command | Role | Reply |
|---|---|---|
| `info` | both | `INFO,app=stage3-uart,role=,baud=,transport_err=`. The peripheral adds `ticks=,skipped=,last_send_err=,tx_busy=`. The central adds `frames=,rejected=,rx_errors=,rx_restart_failed=,last_age_ms=` and, once a packet has arrived, `half=,pos=` with the 18 pattern words it decoded last |
| `b` | both | `BOOTLOADER`, then a reboot into the UF2 bootloader |
| `run <packets>` | central | `RUN,packets=,received=,mismatched=,out_of_order=,rejected=,rx_errors=,rx_restart_failed=,first_tick=,last_tick=,close_tick=,src_skipped=,max_gap_us=,timed_out=` |
| `ping` | central | `PING,seq=,send_err=,timed_out=,mismatched=` with `,rtt_us=` only on a match |

The central sends one ping at a time. Both ping frames use the left half ID and a nonzero sequence in the tick field. The skip field is 0 for a request and 1 for its echo. Each board checks the full pattern. A stale or damaged left-half reply that passes the parser increments `mismatched` while the central keeps waiting. Normal right-half frames cannot answer a ping. A refused send reports its error in `send_err`. After a successful send the central waits up to 20 ms before reporting `timed_out=1`.

A window starts at the first intact packet after the command and spans `packets` ticks from there. It closes on its last tick, or on a later tick when the last one was lost; `close_tick` says which. `src_skipped` is the change in the sender's skip count between the first packet and the closing one, so after a lost last tick it may include ticks past the window. `max_gap_us` is the longest time between two counted packets, timed with the 32768 Hz system clock. The central gives up 2 s after the window should have ended and reports `timed_out=1`.

`rejected` and `rx_errors` count events during the command. `rx_restart_failed` is the unsigned total since transport initialization, sampled at the end of the run. The transport does not retry a refused restart, so a nonzero count means reception is off. Later runs report the same failure.

## Host script tests

```sh
~/.ncs/.venv/bin/python -m unittest discover -s prototyping/stage3-uart
```

These tests use simulated serial replies. To check the wire patterns, echo matching, and clock wrap on the host, run the C tests from the repo root.

```sh
cmake -B build/tests tests/
cmake --build build/tests
ctest --test-dir build/tests -R stage3_pattern --output-on-failure
```
