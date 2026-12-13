# Stage 6 LLPM instrument

A Zephyr app and a host script that measure the Stage 6 rows in [prototyping/README.md](../README.md#stage-6-llpm-wireless-parallel). The app is a measurement instrument, not keyboard firmware, so it lives outside `firmware/`.

The app is a port of the nRF Connect SDK sample `samples/bluetooth/llpm`. It keeps the sample's link setup: Nordic's SoftDevice Controller in LLPM mode, a connection made at the 1 ms vendor interval `0x0D01`, LE 2M PHY, an encrypted link, and the latency service. It differs in three ways:

- The role is fixed per build, so no board waits for a console prompt. The peripheral starts advertising at power-up and runs from a power bank.
- The peripheral streams one 20-byte notification per millisecond, and the central counts them. The sample measures latency only.
- The central counts connection events from the controller's per-event reports, which gives the real interval and where packets were lost.

Transmit power is +8 dBm. Build with `-DCONFIG_BT_CTLR_TX_PWR_0=y` for the SDK default of 0 dBm.

## Build and flash

Set up the toolchain as in [docs/setup.md](../../docs/setup.md). From the repo root, build one image per role, each in its own directory:

```sh
west build -b supermini_nrf52840/nrf52840/uf2 -d build/stage6-central prototyping/stage6-llpm -- -DBOARD_ROOT=$(pwd) -DEXTRA_CONF_FILE=central.conf
west build -b supermini_nrf52840/nrf52840/uf2 -d build/stage6-peripheral prototyping/stage6-llpm -- -DBOARD_ROOT=$(pwd) -DEXTRA_CONF_FILE=peripheral.conf
```

A build without a role file stops while it configures, because Kconfig rejects the Bluetooth options that need a role.

```sh
~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py boards
~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py flash central --port /dev/cu.usbmodemXXXX
~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py flash peripheral --port /dev/cu.usbmodemYYYY
```

`boards` lists each board on USB with its USB serial number and, for this app, its `INFO` reply. `flash` sends `b` to the port, which reboots this app or the Stage 1 app into the UF2 bootloader. It then prints `INFO_UF2.TXT`, copies the image, and checks that the board answers in the role it was given. Pass `--port` whenever more than one board is on USB. A board that is already in the bootloader gets the image, so `flash` refuses `--port` while one is. `--uf2` flashes another image file.

The bootloader waits 3 s for USB after a software reboot and then starts the app again, so `flash` sends `b` up to five times. If that fails, or the board runs firmware without the `b` command, double-tap RST as in [docs/setup.md](../../docs/setup.md) while `flash` waits.

`flash heartbeat` flashes `firmware/` from `build/heartbeat` and passes when a `Heartbeat` log line arrives over USB serial. Build that image first:

```sh
west build -b supermini_nrf52840/nrf52840/uf2 -d build/heartbeat firmware -- -DBOARD_ROOT=$(pwd) -DCONFIG_FAKE_SCAN=y
```

That is the board check for a new board: it boots, its 32 kHz crystal runs, and USB serial works.

## Measure

Both boards connect on their own within a few seconds of power-up. The red LED blinks while a board scans or advertises and stays on while it is connected.

```sh
~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py measure --label 1m
```

`measure` talks to the central only, so the peripheral can sit on a power bank. It runs 100 latency pings and then three stream windows of 10,000 packets, prints each window, writes everything to a JSON file in [results/](results/), and prints the two Stage 6 rows it answers. A measurement that stops part-way, such as on a link that does not come back, still writes and grades the windows it has, and each graded row says how many of the requested windows that was.

| Option | Effect |
|---|---|
| `--packets`, `--runs`, `--pings` | Window length, windows per interval, and latency pings |
| `--avoid 24-33` | Leaves those data channels out of the hop set for the whole measurement |
| `--adapt` | Measures on all channels, then repeats with every channel that missed more than 1% of its events left out. `--adapt-threshold` changes the 1% |
| `--interleave` | Runs `--runs` pairs of baseline and adaptive windows. The baseline runs first in odd pairs and second in even pairs. Use it without `--avoid`, `--adapt`, or `--control` |
| `--control` | Repeats the measurement at the 7.5 ms standard interval, then returns to 1 ms |
| `--label`, `--out` | Output file name and directory |

Each window reports:

- **Interval.** The central's clock time between the first and last connection event of the window, divided by the number of events. The event count comes from the link layer's own event counter. A 7.5 ms fallback reads about 7499 us here.
- **Delivered.** The share of the peripheral's 1 ms ticks whose packet reached the central. This is the Packet delivery row. A window that timed out or lost its link reads `INCOMPLETE` with the number of packets that arrived, which is not a rate.
- **Events intact.** The share of reported connection events with no CRC error and no receive timeout. `rx_timeout` counts events where it heard nothing and `crc_err` packets that failed their CRC. `nak` counts the central's own packets the peripheral rejected.
- **Gaps by ms.** A histogram of the time between consecutive packets, rounded to the millisecond. A 1 ms link puts almost every gap in bucket 1.
- **Missed events by data channel.** WiFi shows as a block of about ten neighbouring channels. A weak signal shows as misses spread over all 37.
- **RSSI.** The central's reading after the window.

A row is graded on the worst window. `between` means above the fail line and below the pass line. Delivery fails outright when any window did not run to its end.

### Compare adaptive and all-channel delivery

1. Build and flash both roles as above. Check that each board reports `tx_dbm=8`. Leave the central on USB. Put the peripheral on a power bank at 3 m with line of sight and both antenna ends clear. Keep both boards in place for the whole comparison.
2. Run six pairs in the same room with 2.4 GHz traffic. An even number gives each mode the first slot equally often, reducing bias if interference drifts.

   ```sh
   ~/.ncs/.venv/bin/python prototyping/stage6-llpm/stage6.py measure --interleave --runs 6 --packets 10000 --label p8-3m-interleaved
   ```

3. Check the measured interval in both tables. In the JSON, compare the two windows in each consecutive pair by their `mode` fields. Keep failed windows and check for missing reports, map errors, and link drops. A failed reset to all channels stops the comparison.
4. Inspect `maps` for the times channels left and rejoined the requested set. Compare the missed fraction in successive samples with the timing of changes in interference. A quiet run with no map changes cannot show recovery. Save the JSON in `results/` and record delivery, placement, and how fast the policy needs to react under Stage 6 in [the plan](../README.md#stage-6-llpm-wireless-parallel).

Every adaptive window starts with all channels and a fresh policy. About once a second the central ranks channels by the fraction of reports with a CRC error or receive timeout. It drops a channel with at least eight reports, at least two misses, and at least 10% loss, worst first. It keeps at least ten channels, as `--adapt` does. Excluded channels get no reports, so after three decisions the central adds them back for a fresh sample. These thresholds are starting values for the bench.

The [Bluetooth Core Specification, Vol 4, Part E, section 7.8.19](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-62/out/en/host-controller-interface/host-controller-interface-functional-specification.html) requires at least one second between host classification commands. The central skips unchanged maps. After an accepted change it leaves 25 ms for the link to switch before it samples again. Delivery still counts the whole window. The trace shows host requests and errors. The exact event when a map takes effect needs a radio check.

### What delivery means at 1 ms

LLPM carries one packet in each direction per connection event, and the link layer learns that a packet arrived only at the next event. A 1 kHz stream fills the link, so there is no spare event for a retransmission. The peripheral holds at most three unacknowledged packets and skips the tick beyond that. It also skips a tick when the stack refuses the notification, and it counts both the same way. A missed event first delays the stream by 1 ms and the next one costs a packet, so over a window delivery tracks the share of events intact. A link layer that loses nothing it accepted leaves the sender's skips as the only loss. The central checks for that: the peripheral reports its skip count in every packet, and `measure` flags a window whose loss differs from the count in the packet that closed it. A match is consistent with no loss on air and does not prove it packet by packet.

At 7.5 ms the link sends several packets per event, so the three-packet limit drops packets while the radio is idle between events. `--control` shows what a fallback looks like in the interval and latency figures. Its delivery figure does not describe a 7.5 ms product link.

### Limits

- The interval is timed with the central's own clock, which also schedules the events. It separates 1 ms from 7.5 ms and cannot show the crystal's own error.
- Timestamps come from the 32768 Hz system clock, so one reading is good to about 30 us.
- The link is encrypted without authentication, as in the sample, and nothing is bonded.
- On a link that is about to drop, a `run` can take up to 50 s to answer while the stack times out.
- The central records any disconnect through the RSSI read, unsubscribe, and channel reset. A drop after the last tick can mark a finished window `INCOMPLETE`. Reconnecting before the report cannot turn an interrupted window into a delivery rate.
- The peripheral restarts its stream at 0 only if it saw the stop first. The central waits for the unsubscribe to complete and then 200 ms before it answers, which covers this.

## Serial protocol

Commands are lines ending in CR, LF, or CR LF, so `screen /dev/cu.usbmodem* 115200` works by hand. Replies are lines whose first comma-separated field is a tag. Errors reply `ERR,<reason>`.

Both roles:

| Command | Reply |
|---|---|
| `info` | `INFO,app=stage6-llpm,role=,addr=,lfclk=,tx_dbm=,bt_err=,llpm_err=,role_err=,connects=,last_disconnect=,connected=` and, while connected, `reported_interval_us=,tx_phy=,rx_phy=,security=`. The central adds `ready=,discovery_err=` and the peripheral `streaming=,ticks=,dropped=` |
| `b` | `BOOTLOADER`, then a reboot into the UF2 bootloader |

`reported_interval_us` is the host stack's view, not a measurement. For the 1 ms interval it holds the vendor code in 1.25 ms units and reads 4161250. `lfclk` is `xtal` when the 32 kHz crystal runs. `llpm_err` is 0 when the controller accepted LLPM mode.

Central only:

| Command | Reply |
|---|---|
| `run <packets>` | `GAPS,ms0=..ms9=`, `CHANNELS,c0=<missed>/<events>..c36=`, `MISSES,n=,m0=..` with the event numbers of the first 48 misses, then `RUN,expected=,received=,stray=,src_dropped=,rx_span_us=,max_gap_us=,reports=,events=,event_span_us=,crc_ok=,crc_err=,nak=,rx_timeout=,rssi_err=,rssi=,timed_out=,connected=` |
| `adaptive <packets>` | Requires all 37 channels. Before the usual `run` reply, prints `MAP,ms=,mask=,reports=,missed=,err=` for the first 16 decisions and `ADAPT,decisions=,changes=,errors=,restore_err=` for the whole window. `ms` counts from subscription. Each mask is the proposed set for the next sample. A rejection leaves the previous set in use. The final reset is separate from `changes` |
| `latency [pings]` | `LATENCY,n=,answered=,min_us=,mean_us=,max_us=`. Each figure is half a round trip through the latency service, as in the sample. Default 100 pings |
| `interval <us>` | `INTERVAL,requested_us=,reported_units=`. 1000 to 7000 are LLPM intervals and 7500 is the shortest standard one |
| `chmap <hex>` | `CHMAP,mask=`. Sets at least two data channels, channel 0 in the lowest bit. `1fffffffff` is all 37 |

## Host tests

```sh
mkdir -p build
stage=prototyping/stage6-llpm
cc -std=c11 -Wall -Wextra -Werror -I"$stage/src" "$stage/src/channels.c" "$stage/test_channels.c" -o build/test-channels
build/test-channels
~/.ncs/.venv/bin/python -m unittest discover -s prototyping/stage6-llpm
```

The C test feeds simulated reports to the central's policy. It moves interference between blocks, leaves excluded channels silent, and checks recovery and the minimum hop set. The Python tests use simulated serial replies to check the commands, saved windows, and grades. Neither test needs a board.
