# Stage 2 MUX instrument

A Zephyr app and a host script that measure the Stage 2 rows in [prototyping/README.md](../README.md#stage-2-mux-scan--magnetic-crosstalk). The app is a measurement instrument, not keyboard firmware, so it lives outside `firmware/`.

The app cycles a CD74HC4051 through channels 0 to 5 and reads AIN0 after each address change. One scan is 6 readings, and the app scans at 1 kHz. The SAADC starts with Stage 1's configuration: internal 0.6 V reference, gain 1/6 (0 to 3.6 V full scale), 12-bit, 3 us acquisition, 4x oversampling in burst mode, and a settle delay of 0 us. The `--settle`, `--acq`, and `--os` options change them. Offset calibration runs at boot and after every change to acquisition or oversampling.

The app drives the SAADC registers itself in polling mode instead of using the Zephyr ADC driver. A driver read spends an unknown, variable time in software between the address change and the start of acquisition, and that time would add hidden settling to every reading. Here the SAADC is started first. The three address lines then change in one write of the port's OUT register, and the app counts CPU cycles from that write to the sample task. The Zephyr GPIO API would set bits and then clear them, so a switch from 3 to 4 would pass through 7. The settle delay is the only gap. Interrupts are off for each scan, so an interrupt cannot add settling or stretch the scan time.

## Wiring

As in the Stage 2 diagram and the Stage 5 pin assignment:

| CD74HC4051 pin | SuperMini |
|---|---|
| COM (output) | AIN0 (P0.02, D19) |
| S0 | P0.17 (D2) |
| S1 | P0.20 (D3) |
| S2 | P0.22 (D4) |
| E | GND |
| VCC | 3.3V |
| GND, VEE | GND |
| CH0 to CH5 | VOUT of the six A1304s |

The app selects channel n by putting n in binary on S2 S1 S0. Channels 6 and 7 are not scanned, but `settle` can switch to them. Tie one to GND or 3.3V for a far-off source that needs no hand on a key. Check Stage 5 conflict 7 before wiring: the MUX supply must match the nRF's VDD.

## Build and flash

Set up the toolchain as in [docs/setup.md](../../docs/setup.md). From the repo root:

```sh
west build -b supermini_nrf52840/nrf52840/uf2 prototyping/stage2-mux -- -DBOARD_ROOT=$(pwd)
~/.ncs/.venv/bin/python prototyping/stage2-mux/stage2.py flash
```

The build writes `build/stage2-mux/zephyr/zephyr.uf2`. Add `-p always` when `build/` last held another app. `flash` works as in the Stage 1 instrument: it sends `b` to the `--port` you pass or the only Zephyr USB serial port, waits for the UF2 bootloader, copies the image, and checks that the app answers. A board running firmware without the `b` command needs a double-tap on RST first.

## Measure

Each command prints what to do, waits for Enter, captures, writes a CSV to `tmp/stage2-mux/` (`--out` changes it), and prints its rows. Run them in this order, because the settle delay that `settle` finds is the one to pass as `--settle` to the others.

| Command | What you do | Rows it answers |
|---|---|---|
| `stage2.py channels` | Hands off for 1 s, then press each key to bottom-out once, in channel order from 0, about 1 s each (15 s) | Issue #19's "Done when" |
| `stage2.py settle --from A --to B` | Hold the key on channel A at bottom-out for the whole sweep, and leave B at rest | MUX settling |
| `stage2.py scan --settle S` | Hands off (2 s) | 18-key scan time |
| `stage2.py crosstalk --key K --near J --settle S` | Hands off for 1 s, then press K to bottom-out and hold it about 1 s, 5 times. Touch no other key (20 s) | Electrical crosstalk, Magnetic crosstalk at 19mm |
| `stage2.py record --settle S` | Hands off for 1 s, then what the procedure you are recording for says (60 s) | None. [stage4-replay](../stage4-replay/README.md) reads the CSV |

`--seconds` changes a stream's length, `--yes` skips the Enter prompt, and `--port` picks the board. `--settle`, `--acq`, and `--os` set the app before the measurement and stay set until the board resets. The CSV's `#` line records the app's settings and, for a stream, how many scans were late or dropped. Stream CSVs have one row per scan, `t_ms,scan_ns,conv_ns,ch0,...,ch5`, where `t_ms` is the app's scan index. A dropped scan, or a frame line that arrives malformed, leaves a gap in `t_ms`, and a dropped or late scan marks that capture's graded rows `inconclusive`. `scan` is the exception: each frame times itself, so gaps do not change it.

### Channels

This checks issue #19's "Done when": every channel reads, and each shows only its own key. It passes when every channel shows a press, the first presses arrive in channel order, and no other channel moves a quarter as far as the held one. A swapped pair of address lines breaks the order. A stuck line makes one channel follow another's key and leaves a channel without a press.

### 18-key scan time

`scan_ns` runs from the first address change to the last result, and `conv_ns` is the part spent starting the SAADC and converting. The script prints each channel's rest mean and sigma, then grades this arithmetic on the worst scan:

```
18-key time = 6-key scan + 2 x conv
```

The three MUXes share address lines, so an 18-key scan makes the same 6 address changes and settle waits as this one and converts 3 AINs at each address instead of 1. Each extra AIN costs one start and one conversion. That models three single-channel bursts per address, which is how oversampling has to run with three inputs: the SAADC oversamples only with one channel enabled. The figure is arithmetic, not a measurement. It assumes AIN5 and AIN7 convert as fast as AIN0 and that changing the SAADC input between bursts costs nothing beyond the start. The script also prints 3 x the 6-key scan, which is the Stage 5 fallback where the three MUX outputs share one AIN and every key gets its own switch and settle.

The oversampling comparison in Stage 5 ("single-channel oversampled bursts against multi-channel scans averaged in software") is half reachable with one MUX. Run `scan --os 4` and `scan --os 1` to get the burst cost and the noise at each setting. A multi-channel scan needs AIN5 and AIN7 wired, so the instrument does not model it.

### MUX settling

For each delay from 0 to 100 us, the app runs `step A B` and `step B A`, 200 switches each. A step selects the first channel, waits 200 us, longer than any swept delay, converts it so the SAADC's sampling capacitor holds its voltage, as the previous key in a scan leaves it, then selects the second channel, waits the delay, and converts. The reading after a switch is compared with the same channel's settled reading from the other step at the same delay. It counts as settled within the larger of 1 count and 3 standard errors of the difference of the two means. The result is the shortest delay from which every longer delay is settled, taken over both directions. A reading that is off again at a longer delay pushes the result past it.

The graded value is the time from the switch to the sample: the delay plus the acquisition time, because the SAADC holds its sample at the end of acquisition. The row also prints the delay alone, which is the value to pass as `--settle`. A sweep that is already settled at 0 us shows only that the MUX settles within the acquisition time. At the default 3 us that passes. With a longer `--acq` the acquisition time sets the number, not the MUX, so the row is `inconclusive`; rerun with `--acq 3`. The sweep runs at 1x oversampling, because the later samples of a burst see more time and their average would hide a residual, and it restores the previous oversampling and settle delay when it ends. The row is `inconclusive` when A and B read less than 200 counts apart, which is what a key that was not held looks like.

### Crosstalk

Each other channel's shift is the median of its readings while K is held, at least 90% of its deepest, minus its median while K rests, within 10% of rest. Name the channels whose sensors sit 19.05 mm from K's in `--near`. Every other channel counts as far. The command refuses a `--near` that includes the channel scanned right after K, because that channel's electrical carry-over from K would land in the magnetic row; pick another K or rewire.

- **Electrical crosstalk:** the largest shift on a far channel. It includes any magnetic coupling from farther away, so it is an upper bound.
- **Magnetic crosstalk at 19mm:** the largest shift on a near channel. It includes any electrical crosstalk on that channel, so it is an upper bound as well. If it fails, compare it with a run at a longer `--settle`: crosstalk that shrinks with the delay is electrical.

Both need at least 3 presses on K, and a press counts from half the deepest travel.

## Serial protocol

Commands are lines ending in CR, LF, or CR LF, so `screen /dev/cu.usbmodem* 115200` works by hand. Replies are lines whose first comma-separated field is a tag.

| Command | Reply |
|---|---|
| `info` | `INFO,app=stage2-mux,rate_hz=1000,keys=6,scan=0-1-2-3-4-5,settle_us=,acq_us=,oversampling=,resolution=12,fullscale_mv=3600,cpu_hz=64000000,setup_err=` |
| `set settle <0-100>` | `OK,settle_us=,acq_us=,oversampling=` |
| `set acq <3\|5\|10\|15\|20\|40>` | The same, after recalibrating |
| `set os <1\|2\|4\|8\|16>` | The same, after recalibrating |
| `stream [ms]` | `STREAM_START,rate_hz=1000,n=,settle_us=,acq_us=,oversampling=`, then `F,<index>,<scan_ns>,<conv_ns>,<r0>,...,<r5>` per scan with readings in scan order, then `STREAM_END,n=,late=`. No duration streams until the next input byte |
| `step <from 0-7> <to 0-7> [n 2-1000]` | `STEP,from=,to=,settle_us=,n=,from_mean=,to_mean=,to_sigma=,to_min=,to_max=`. Default n is 200 |
| `b` | `BOOTLOADER`, then a reboot into the UF2 bootloader |

Any input byte stops a running `stream`, and that byte is discarded. An LF right after a CR is part of that CR's terminator. Errors and unknown commands reply `ERR,<reason>`. Readings are 12-bit counts, and sigma uses n - 1. Scans follow an absolute 1 ms schedule, and `late` counts scans that started a full period or more after their slot.

## Not covered

- The PPI scan chain (#22). Stage 2 falls back to it only if this plain scan misses 500 us.
- AIN5 and AIN7, which need a three-MUX build.
- Radio coexistence on the AIN pins. The app has no radio, so BLE with scanning active is a later test.
