# Prototyping Plan

Validate every risky assumption before PCB fabrication. 6 stages.

## Risk Map

| # | Assumption | If Wrong |
|---|-----------|----------|
| 1 | SAADC has enough resolution for rapid trigger | Full redesign |
| 2 | A1304 + Owlab Ti HE produces usable analog curve | Wrong sensor/switch |
| 3 | MUX scanning >=1kHz and clean | Different topology |
| 4 | Rapid trigger works at achievable resolution | Core feature fails |
| 5 | Depth-based HRM feels better than time-based | Key selling point gone |
| 6 | UART over TRRS reliable at speed | Wiring rework |
| 7 | SuperMini has enough analog pins | Must go bare chip |
| 8 | LLPM works on third-party modules | Wireless compromised |
| 9 | Magnetic crosstalk manageable at 19mm | Shielding needed |

**Order:** Sensor + ADC (risks 1-4) gate everything. Magnetic crosstalk tested in Stage 2. LLPM runs in parallel.

## Mitigations

| Risk | Stage | Mitigation |
|------|-------|------------|
| ADC resolution insufficient | S1 | Oversampling 4-8x, higher-sensitivity sensor, external ADC |
| MUX crosstalk | S2 | 100nF input caps, increase settling time |
| Magnetic crosstalk | S2 | Software compensation, mu-metal shielding |
| LLPM on third-party modules | S6 | Fall back to 7.5ms BLE, use Nordic PCA10059 |
| UART reliability | S3 | Drop to 500kbaud, check cable quality |
| Home row mod misfires | S4 | Per-finger threshold tuning, release confirmation |

## Stage 1: Single Key ADC

**Goal:** A1304 + Owlab Ti HE + nRF52840 SAADC -> clean analog curve.

```
[SuperMini] -- 3.3V/GND/AIN0 -- [A1304 on adapter] <- under [Owlab Ti HE]
```

**Firmware:** [stage1-adc/](stage1-adc/) samples AIN0 at 1 kHz over USB serial (12-bit, 1/6 gain, 4x oversampling). Its `stage1.py` captures each measurement below and prints the pass/fail table.

**Measure:**
1. Rest ADC value (zero-point)
2. Bottom-out ADC value (max-point)
3. Noise floor: 1000 samples at rest -> sigma
4. Slow press curve: linearity check
5. Rapid tap x50: waveform quality
6. Repeatability: same depth 20x

| Metric | Pass | Fail |
|--------|------|------|
| Usable ADC range | >500 counts | <200 |
| Noise sigma at rest | <5 counts | >20 |
| Linearity | Monotonic | Dead zones |
| Repeatability | <10 count variation | >50 |

**If fail:** Different gain, oversampling 4-8x, different sensor (DRV5055).

### Result: SAADC noise floor without a sensor (2026-11-24)

Measured on a bare micro-nrf ProMicro nRF52840, powered from a Mac over USB, in three sessions. Each run took 1000 readings at 12-bit, gain 1/6, with a 1 ms sleep after each read. The table uses the internal reference. Each figure is the median sigma, in counts, of 5 runs; a range spans the medians of the sessions that measured that row.

| Input | Acquisition | 1x | 4x | 16x |
|---|---|---|---|---|
| AIN0 - AIN0, differential (converter alone) | 10 us | 1.51 to 1.59 | 0.88 to 0.89 | 0.53 to 0.55 |
| AIN0 - AIN0, differential (converter alone) | 3 us | 1.57 to 1.60 | 0.89 to 0.91 | 0.53 to 0.54 |
| VDD, single-ended | 10 us | 5.2 to 7.1 | 2.7 to 3.0 | 1.4 to 1.5 |
| VDD, single-ended | 3 us | 4.7 | 2.3 to 2.4 | 1.4 |

Differential counts are twice the size of single-ended counts in volts.

- **Drift within a session.** In both sessions that interleaved 10 us and 3 us runs, VDD 1x sigma at 10 us rose from about 5.4 to 5.7 in rounds 1 and 2 to 6.7 to 7.1 in rounds 3 to 5. The 3 us runs in the same rounds stayed at 4.5 to 5.0. The cause is unknown.
- **Oversampling.** 4x cuts sigma by about 1.7x to 1.8x on the differential input and 1.9x to 2.4x on VDD. 16x helps less than 1/sqrt(N) predicts on the differential input, about 2.9x instead of 4x, as the readings approach the 12-bit quantization floor.
- **Acquisition time.** On the VDD input, 3 us was no noisier than 10 us. The tied-input differential rows compare residual noise only; they do not measure settling of a real signal.
- **Reference.** In session 1, a VDD/4 reference read about 5% less noise than the internal reference once scaled to the same signal swing (4.9 against 5.2 counts at 1x). That compares the supply against a reference derived from the same supply, so it does not settle the reference for the A1304.
- **Offset.** The differential input reads about -7 counts (-12 mV) with no signal. Run offset calibration at boot and after temperature changes.

**Implication.** Single samples sit around the 5-count pass line, and 4x oversampling gives 2.3 to 3.0 counts. With a 3 us acquisition and about 2 us per conversion, 4x takes about 20 us per key, so 18 keys need about 360 us of conversion time. That leaves about 140 us of Stage 2's 500 us budget for MUX settling and scan overhead, neither of which this test timed. With a 10 us acquisition, conversion alone needs about 864 us. At 800 counts per 3.4 mm, 3 sigma at 4x is at most 0.04 mm, so the ADC alone does not limit rapid trigger on the bench.

**Not measured.** A1304 noise, the real rest-to-bottom-out range, and settling through the MUX. Stage 1 with a sensor answers the first two, Stage 2 the third.

## Stage 2: MUX Scan + Magnetic Crosstalk

**Goal:** 6+ keys via MUX, fast and clean. Magnetic crosstalk at 19mm spacing.

```
[SuperMini] -- AIN0 (P0.02) <- MUX output
            -- P0.17/20/22 (pins D2/D3/D4) -> MUX S0/S1/S2 (shared address)
[CD74HC4051M96 on adapter] -- CH0-CH5 <- 6x A1304 under 6x switches
```

Keep P0.13 and P0.15 off the MUX: P0.13 switches the VCC LDO and P0.15 drives the user LED.

Space 2-3 switches at 19.05mm center-to-center for crosstalk test.

**Firmware:** [stage2-mux/](stage2-mux/) scans MUX channels 0-5 at 1 kHz with a settable settle delay after each address change, reading AIN0 with the Stage 1 SAADC settings. Its `stage2.py` checks that each channel reads its own key, sweeps the settle delay, times the scan, and measures crosstalk, then prints the rows below. The 18-key scan time is arithmetic from the 6-key scan.

| Metric | Pass | Fail |
|--------|------|------|
| 18-key scan time | <500us | >1000us |
| MUX settling | <5us | >20us |
| Electrical crosstalk | <5 counts | >20 |
| Magnetic crosstalk at 19mm | <3 counts | >10 |

**If fail:** PPI for hardware-automated scanning. 100nF on MUX inputs. Software crosstalk compensation.

## Stage 3: UART Over TRRS

**Goal:** Reliable inter-half analog data at 1kHz.

```
[SuperMini #1 - Peripheral] -- TX/RX -- TRRS -- RX/TX -- [SuperMini #2 - Central] -- USB
```

**Firmware:** Peripheral packs its 18 key depths into a 31-byte packet (sync + half id + 18x12bit + CRC-16), sends at 1Mbaud. Central receives, validates, outputs USB HID.

**Instrument:** [stage3-uart/](stage3-uart/) runs the firmware's Packet and Transport modules with the role fixed per build. The peripheral sends a test-pattern packet at 1 kHz over UART0 (TX D1, RX D0), and the central counts lost packets, parser rejects, and CRC false passes. `stage3.py measure` grades packet loss. `stage3.py latency` times UART round trips on the central, including the peripheral's wait for its next transmit slot. Scan-to-decode latency still needs a separate bench measurement.

| Metric | Pass | Fail |
|--------|------|------|
| End-to-end latency | <2ms | >5ms |
| Packet loss | <0.01% | >0.1% |

**If fail:** Drop to 500kbaud, check cable quality.

## Stage 4: Rapid Trigger + Home Row Mods

**Goal:** Validate core HE algorithms with real hardware data.

### 4A: Rapid Trigger

State machine: `IDLE -> ACTIVE -> RELEASING -> ACTIVE...`

Triggers on direction reversal past sensitivity threshold. Test at 0.1, 0.2, 0.5mm sensitivity.

**Critical calculation:**
```
Min sensitivity = noise_sigma x 3 (in mm)
Example: sigma=3 counts, 800 counts/3.4mm -> 3sigma = 0.04mm -> min ~0.05mm
```

### 4B: Depth-Based Home Row Mods

```
Other hand or a thumb taps a key while past depth_threshold -> HOLD (modifier)
Held past time_threshold, at any depth                      -> HOLD
Same hand presses a key that is no home row mod             -> TAP (letter)
Released before any of these                                -> TAP
```

A home row key past its `depth_threshold` goes up at the actuation depth, not at a rapid trigger reversal, until it is decided as a letter.

The first plan made a key a modifier as soon as it crossed `depth_threshold`. A letter pushed to the bottom crosses it too, and until it comes up it reads the same as a hold. Published keypress durations average 116 ms, and typists' averages run from 80 to 150 ms ([Dhakal et al. 2018](https://www.pokristensson.com/pubs/DhakalEtAlCHI2018.pdf)). So no rule that looks at one key can be a modifier within 50 ms and also leave letters alone that go past its hold depth. This choice rests on made-up strokes, not on recordings. If the recordings show that each finger's deepest letter is shallower than its shallowest hold, depth alone would work after all, and faster.

Type "the cat sat" x100 sentences. Count false modifier activations. Compare to time-only baseline.

**Tool:** [stage4-replay/](stage4-replay/) replays Stage 1 and Stage 2 recordings through the firmware's calibration and pipeline on the computer, all keys of a recording together, and prints the rows below. Its `stage4.py taps` grades the two rapid trigger rows, `typing` grades false activations, and `holds` grades keys held alone. `shortcuts` says how many shortcuts come out right and how late their keys reach the host, which the plan sets no limit for. The last three score the time-only baseline on the same recordings. No real recording exists yet, so no typing has been graded and no row has a result. The six Stage 2 keys can type "the cat sat" without its spaces, and mixed prose waits for a full board.

| Metric | Pass | Fail |
|--------|------|------|
| RT min sensitivity | <=0.2mm | >0.5mm |
| RT false triggers | 0/1000 | >1/100 |
| HRM false activations | <1/500 keystrokes | >1/50 |
| HRM key held alone | every hold is a modifier, after its time_threshold | a hold is not |

**If fail:** SAADC oversampling, moving average filter, per-finger depth thresholds, release confirmation.

## Stage 5: Pin Audit

**Goal:** SuperMini vs bare chip decision.

**Need per half:** 3 AIN (MUX outputs) + 1 AIN (battery) + 3 GPIO (MUX addr) + 2 GPIO (UART) + USB + reset = 12-13 pins.

SuperMini exposes 18 header GPIO, 3 of them analog (see Result). Map requirements to actual pins.

| Finding | Action |
|---------|--------|
| >=4 AIN + >=6 GPIO free | Use SuperMini |
| Tight on GPIO | Creative pin sharing |
| <3 usable AIN | Bare chip |

### Result

Desk audit, done before the Stage 2 hardware (#21). Sources:

- Header map: the board comment in `supermini_nrf52840_common.dtsi`, which matches ZMK's nice_nano `arduino_pro_micro_pins.dtsi`.
- Analog channels and radio-adjacent pins: nRF52840 Product Specification v1.9, Table 61 (aQFN73 ball assignments).
- What the pads and the battery circuit connect to: two SuperMini teardowns, [sasodoma/nrf52840-promicro](https://github.com/sasodoma/nrf52840-promicro) (KiCad reverse-engineering) and [joric/nrfmicro#80](https://github.com/joric/nrfmicro/issues/80).

**Needs beyond the Stage 5 list.** `docs/architecture.md` and `docs/hall-effect.md` add no pins. Checked:

- MUX enable: each CD74HC4051 drives its own AIN, so each E pin ties to GND. 0 pins.
- LED: the user LED is on-board at P0.15, and the charge LED is wired to the charger. 0 header pins.
- Power switch: a switch in series with B+ needs no sense pin, and no doc asks for one.
- Reset and USB: the RST header pin (P0.18, `gpio-as-nreset`) and the USB-C connector's dedicated D+/D-. 0 GPIO.
- Sensor power: 18 A1304s draw about 139 mA typical and 162 mA max (7.7 and 9 mA each, datasheet, no output load). That is about 5.4 h on the 750 mAh cell at typical draw, sensor-only arithmetic rather than a measured runtime. Whichever rail feeds the sensors must hold 3.0-3.6 V at 162 mA; verify it at that load. Wireless use will need to switch sensor power. The P0.13 VCC rail can do it with 0 extra pins if sensors and MUXes run from VCC. A separate load switch costs 1 GPIO.

**Pin assignment.** The same on both halves.

| Function | Header | nRF pin | Note |
|---|---|---|---|
| MUX 0 output | D19 | P0.02 / AIN0 | Stage 2 wiring. Up to 10 kHz |
| MUX 1 output | D20 | P0.29 / AIN5 | Up to 10 kHz |
| MUX 2 output | D21 | P0.31 / AIN7 | Up to 10 kHz |
| MUX S0, S1, S2 (shared) | D2, D3, D4 | P0.17, P0.20, P0.22 | Stage 2 wiring. No radio restriction |
| UART TX to TRRS | D1 | P0.06 | Board UART0 pinctrl |
| UART RX from TRRS | D0 | P0.08 | Board UART0 pinctrl |
| Battery voltage | none | VDDH, SAADC input VDDHDIV5 | See battery sensing |
| MUX enable (x3) | none | GND | |

Used: 3 AIN and 5 GPIO.

**Spare pins.** None has an analog channel. The PS limits pins near the radio to signals up to 10 kHz.

| Pins | Limit |
|---|---|
| D5 (P0.24), D6 (P1.00), D7 (P0.11) | None |
| D8 (P1.04), D9 (P1.06), D14 (P1.11), D15 (P1.13), D18 (P1.15) | Up to 10 kHz |
| Center pads P1.01, P1.02, P1.07 | Up to 10 kHz. Solder pads, not header pins |
| D10 (P0.09), D16 (P0.10) | NFC pins while UICR.NFCPINS is set. The nice!nano bootloader clears it (`CONFIG_NFCT_PINS_AS_GPIOS` in Adafruit bootloader 0.6.0 and 0.6.2), so they are likely GPIO on our boards. Up to 10 kHz |

That leaves 8 spare header pins with an erased UICR, 10 if the bootloader has cleared UICR.NFCPINS, or 13 with the center pads too. Read UICR.NFCPINS on a board to confirm.

**Battery sensing.** The SuperMini has no working battery divider. The nice!nano v1 divided the battery onto P0.04 (AIN2). The SuperMini schematic draws that divider unpopulated, and the teardown found its trace goes to P0.24 (D5), which has no analog input. P0.04 reaches no header pin or pad. The battery is readable only as VDDH through the SAADC's internal VDDHDIV5 input, which is what ZMK's nice!nano v2 target does (`zmk,battery-nrf-vddh`). Confidence: high that no analog pin carries battery voltage. Two teardowns agree, and neither ZMK's header map nor pdcook's SuperMini Arduino variant routes P0.04 anywhere. Not measured on our boards. With USB connected, VDDH follows USB instead of the cell, so the reading is valid only on battery. In Phase 1 that affects only the central half, which runs on USB.

**Conflicts**

1. No analog headroom. The header has exactly 3 AIN pins and all 3 carry MUX outputs. A fourth analog input (a battery divider, a fourth MUX, a thermistor) does not fit. The fallback without a bare chip: tie the three MUX outputs to one AIN and select a MUX with its E pin, using 3 spare GPIO. That frees 2 AIN. The SAADC has one converter, and its scan mode converts channels one after another, so the fallback costs no parallelism. It costs MUX switching: 18 select-and-settle steps per scan instead of 6, which must still fit Stage 2's 500us budget.
2. UART0 on P0.06/P0.08 is the console in the base (J-Link) variant (`supermini_nrf52840.dts`). The PS allows only one peripheral per GPIO, so moving the TRRS link to UARTE1 on the same pins does not help while the console holds them. Either move the base variant's console to RTT and give UART0 to the TRRS link, or put one UART on another pin pair from the unrestricted spares (D5, D6, D7). The 10 kHz pins are too slow for a UART while the radio runs. The UF2 variant logs over USB CDC ACM and leaves UART0 off.
3. D10 and D16 are NFC pins until UICR.NFCPINS is cleared, either by `nfct-pins-as-gpios` or by the nice!nano bootloader. Confirm on the board before wiring them.
4. The board owns P0.13 (VCC rail) and P0.15 (LED). Neither is a header pin.
5. ZMK's `D18/A0`-style names are Arduino labels, not nRF channels. A0 is P1.15 and A6 is P0.22, and neither is analog. Only D19, D20, and D21 carry AIN.
6. D5 (P0.24) carries the divider footprint. The teardowns report it unpopulated. Check a board before relying on D5.
7. Wiring 3.3 V MUXes straight to the pins assumes the nRF's own VDD is 3.3 V. Powered through VDDH, the nRF sets VDD, and with it the GPIO high level and the highest voltage a pin or SAADC input may see, from UICR REGOUT0, which defaults to 1.8 V when the UICR is erased. The nice!nano bootloader writes 3.3 V there (Adafruit bootloader 0.6.2, `UICR_REGOUT0_VALUE` in `src/boards/nice_nano/board.h`). Our board files configure only REG1, not REGOUT0. On a base-variant (J-Link) board, measure VDD, not only the header VCC, before connecting the MUX.

**Verdict.** On paper, the proposed pinout for one half fits the SuperMini with eight header spares on an erased UICR, likely ten on boards flashed through the nice!nano bootloader. Against the finding table it has 3 usable AIN, which is neither >=4 nor <3, and 5 GPIO used. Adding the center pads would raise the spares to 13. The fourth AIN in the need list was the battery, and VDDH reads the battery without a pin, so 3 AIN cover the design. There is no analog margin: the fit holds only while a half needs 3 analog inputs. The board decision stays with #37.

**Unconfirmed until Stage 2 (#21)**

- Scan topology: whether 3 parallel MUX outputs with shared address lines scan 18 keys in under 500us. A different topology changes the AIN and GPIO counts.
- Oversampling: Stage 1's 4x oversampling does not carry straight over to a three-channel scan. The PS says to oversample only with one channel enabled, and the pinned Zephyr SAADC driver returns `-EINVAL` for oversampling with more than one active channel (`get_oversampling` in `drivers/adc/adc_nrfx_saadc.c`, sdk-zephyr `ncs-v3.2.1`). Stage 2 must benchmark separate single-channel oversampled bursts against multi-channel scans averaged in software.
- AIN5 and AIN7: Stage 2 wires one MUX on AIN0, so the other two channels stay untested until a 3-MUX build.
- Radio coexistence: PS Table 61 marks all three AIN pins "standard drive, low frequency I/O only" (up to 10 kHz), and Nordic says on DevZone that reading faster signals on them can also cost radio packets. The limit is on how fast the signal at the pin changes, which the MUX switching sets, not on the SAADC sample rate. Validate BLE with scanning active.
- Board checks, needing hardware rather than Stage 2: the VDDH battery reading, and that our boards match the teardowns (center pads P1.01/P1.02/P1.07, no P0.04 pad).

## Stage 6: LLPM Wireless (parallel)

**Goal:** Prove 1ms LLPM on SuperMini, not just Nordic dev kits.

```
[SuperMini #1 - Peripheral] <-- LLPM BLE --> [SuperMini #2 - Central] -- USB
```

**Firmware:** [stage6-llpm/](stage6-llpm/) ports `samples/bluetooth/llpm` with the role fixed per build. The peripheral sends a 20-byte payload at 1 kHz, and the central counts the packets and the connection events. Its `stage6.py` flashes both boards and prints the interval and delivery rows below.

| Metric | Pass | Fail |
|--------|------|------|
| Connection interval | 1ms | Falls back to 7.5ms |
| Packet delivery | >99.9% | <99% |
| Range | >2m | <1m |

**If fail:** Check `CONFIG_BT_LL_SOFTDEVICE=y`, `CONFIG_BT_CTLR_SDC_LLPM=y`. Fallback: 7.5ms BLE + Nordic PCA10059 dongle.

### Result: LLPM between two SuperMinis (2026-11-28 and 2026-11-29)

Measured between two bare micro-nrf ProMicro nRF52840 boards running [stage6-llpm/](stage6-llpm/) on nRF Connect SDK v3.2.1: SoftDevice Controller in LLPM mode, LE 2M PHY, encrypted link. The central stayed on a Mac's USB port. The peripheral was on the same Mac at the desk, about 20 cm away, and on a USB power bank at 1, 2, 3, and 5 m. The 3 m placement and the 5 m placement with line of sight were measured in a second session the same night, under three hours after the first, to answer the Range row. One window is 10,000 packets of 20 bytes at 1 kHz, and each row below has three windows unless it says otherwise. The Mac was on a 2.4 GHz WiFi network on channel 1, and its scan also listed a network on channel 6.

**Board check.** All three boards report the nice!nano UF2 bootloader 0.6.0 with S140 6.1.1. Boards 2 and 3, flashed for the first time, ran the heartbeat firmware with USB serial output; board 1 had run it before. On all three the 32 kHz crystal started and the controller accepted LLPM mode, so none needs the RC clock build. Boards 1 and 2 form the pair. Board 3 only passed the board check.

| Metric | Pass | Fail | Measured | Result |
|--------|------|------|----------|--------|
| Connection interval | 1ms | Falls back to 7.5ms | 1000.0 us per connection event, averaged over each window, in every window that ran to its end: 70 windows at 0 dBm and +8 dBm, from the desk to 5 m | PASS |
| Packet delivery, +8 dBm | >99.9% | <99% | At the desk: 99.61 to 100.00% over seventeen windows, fourteen of them above 99.9% | between |
| Packet delivery, 0 dBm | >99.9% | <99% | At the desk: 98.77 to 99.68% over five windows | FAIL |
| Range | >2m | <1m | At +8 dBm with line of sight the link held the 1 ms interval at 3 m and at 5 m, 20 windows, and never dropped. At 0 dBm it held at 2 m and dropped at 5 m without line of sight | PASS for the link. Delivery at 3 m and 5 m is below the delivery rows' fail line in the worst window |

Each row is graded on its worst window. Eleven of the seventeen +8 dBm desk windows are from the first session and read 99.88 to 99.99%. Six are from the second session and read 99.61 to 100.00%. The table does not say what delivery the Range row needs, so the next table gives delivery at every placement.

Every placement, on all 37 data channels and with the listed channels left out of the hop set:

| Placement | TX power | RSSI | Delivery, all channels | Delivery, channels left out |
|---|---|---|---|---|
| Desk, about 20 cm, both on USB | 0 dBm | -56 to -48 dBm | 98.77 to 99.68% (5 windows) | 99.79 to 99.89% (24 to 33) |
| Desk, about 20 cm, both on USB | +8 dBm | -49 to -35 dBm | 99.61 to 100.00% (17 windows) | No channel missed over 1% in the five first-session windows checked for it |
| 1 m, boards flat against the power bank and the laptop | 0 dBm | -80 to -73 dBm | 58.38 to 68.69% | 76.91 to 80.51% (24 to 33) |
| 1 m, antenna ends in free air | 0 dBm | -55 to -53 dBm | 96.47 to 98.42% | 98.51 to 99.13% (24 to 33) |
| 2 m, antenna ends in free air | 0 dBm | -71 to -62 dBm | 87.26 to 90.94% | 97.53 to 98.08% (24 to 33) |
| 2 m, antenna ends in free air | +8 dBm | -67 to -52 dBm | 99.05 to 99.42% (4 windows) | 99.57 to 99.66% (11, 26 to 31) |
| 3 m, line of sight, antenna ends in free air | +8 dBm | -77 to -61 dBm | 88.16 to 89.18% (5 windows), then 96.54 to 98.64% (5 windows) | 83.32 to 99.92% (5 windows, 21 channels left out) |
| 5 m, line of sight, antenna ends in free air | +8 dBm | -64 to -60 dBm | 98.52 to 99.17% (5 windows) | Not run |
| 5 m, no line of sight | 0 dBm | -87 to -85 dBm | No window ran to its end. 50, 118, and 0 packets arrived, and the link dropped 3 times | Not graded |

- **The interval is real.** By the central's clock the connection events of every window averaged 1000.0 us apart. The latency service read 0.91 to 0.97 ms as half a round trip, 1.2 ms during the first set at 3 m, and 1.3 to 1.5 ms on the two weakest 0 dBm links. As a control, the same link switched to the 7.5 ms standard interval averaged 7498.9 to 7499.7 us per event and read 6.15 to 6.18 ms latency. No window's average moved off 1000.0 us without that switch.
- **A missed event costs a packet.** LLPM carries one packet per direction per connection event, so a 1 kHz stream leaves no event free for a retransmission. In every 1 ms window of the first session that ran to its end, 44 in all, delivery matched the share of connection events the central received intact to within 0.5 points. In each of them the number of missing packets equalled the sender's own count of ticks it skipped. That was read from the first session's JSON before it was lost, and the output that survives can confirm it only for the 15 windows at 3 m and 5 m whose JSON was kept. Equal counts are what a link layer that loses nothing it accepted would give. The count is read from the packet that closes the window, so it is not a proof for each packet. The sender skips a tick when three packets wait for the controller, which holds up to three more, or when the stack refuses the notification; the instrument does not tell the two apart.
- **Interference in WiFi-sized blocks sets the delivery figure.** The misses sit in three blocks of data channels, 0 to 9, 11 to 20, and 23 to 32, which are the spans of WiFi channels 1, 6, and 11. At 2 m and 0 dBm, 94% of 3216 missed events were in those blocks. The Mac was on channel 1 and saw a network on channel 6. Its scan showed none on channel 11, so that source is inferred: at the desk and 0 dBm the misses on data channels 27 to 30 came at multiples of 122.9 ms, a beacon-like rhythm. Leaving channels out moves the loss to the next block. At 1 m it moved to data channels 0 to 8, under the Mac's own WiFi.
- **A hop set chosen once does not last.** At 3 m the busy blocks were about four data channels wide and came and went. With the boards untouched, one set of five windows read 88.16 to 89.18% and the next, minutes later, 96.54 to 98.64%. After that set, with the 21 channels that had missed more than 1% left out, four of five windows read lower, 83.32 to 92.14%. No all-channel window ran alongside, so this shows that the chosen set did not avoid the later losses, not what all 37 channels would have given. A block had appeared on the channels still in use, first on 18 to 21, where one channel lost 497 of its 589 events in a window, then on 33 to 35. The fifth window, with those quiet, read 99.92%. Between the two all-channel sets, a first pass with 27 channels left out produced no window: the script got no reply from the central within 60 s. The cause is not known. The working copy was deleted during that minute, the central's connect count did not change, and a 3000-packet window typed by hand right after, on the same ten channels, delivered all 3000.
- **Antenna placement is worth 20 dB.** At 1 m, moving both boards off the power bank and the laptop so the antenna end stood in free air raised RSSI from about -75 dBm to -54 dBm and delivery from 58-69% to 96-98%.
- **+8 dBm is worth more than the channel map.** At 2 m it raised delivery from 87-91% to 99.05-99.42%, where leaving out channels 24 to 33 at 0 dBm reached 97.5-98.1%. The peripheral's packet is on air for about 170 us of each millisecond. The nRF52840 datasheet puts transmit current about 10 mA higher at +8 dBm than at 0 dBm, so the average cost is under 2 mA, against about 139 mA for one half's sensors.
- **5 m is in range with line of sight at +8 dBm, and out of range without it at 0 dBm.** With line of sight the signal at 5 m was -64 to -60 dBm, against -77 to -61 dBm at 3 m. The cause of the stronger reading at the longer distance was not measured. Without it, at 0 dBm and -86 dBm, the misses spread evenly over all channels, which is a signal at the receiver's limit and not interference.

**Implication.** Risk 8 as written is answered: the SuperMini runs LLPM at a true 1 ms interval. Its RSSI of -54 dBm at 1 m and 0 dBm with clear antennas does not point to a faulty antenna, though no reference board was measured. What the stage did not expect is that 1 kHz over a 1 ms link has no margin, so delivery equals the share of connection events that get through. In this room no placement held the 99.9% line in every window. Fourteen of seventeen desk windows at +8 dBm were above it, and beyond the desk one window was, at 3 m with channels left out. Delivery at 0 dBm fails, and the fallback this stage names for a fail is 7.5 ms BLE with a Nordic PCA10059 dongle. Before taking that fallback, the wireless design can use what this result shows:

1. Run +8 dBm on both ends.
2. Keep the antenna end clear of metal. This bears on the PCB layout and on the aluminium case in Phase 4.
3. Send the current key state in every packet, so that a missed event delays a report by 1 ms. A key state that outlasts the gap still arrives; a press and release that both fall inside one gap do not. The longest gap between packets at +8 dBm was 2 ms at the desk, 4 ms at 2 m, 7 ms at 3 m, and 5 ms at 5 m.
4. Keep choosing the hop set from the controller's per-event reports. Neither a fixed list nor one choice per session works, because the busy channels changed between placements and between windows at one placement.

**Adaptive follow-up ([#95](https://github.com/flwrenn/hallmark/issues/95)).** The [interleaved bench check](stage6-llpm/README.md#compare-adaptive-and-all-channel-delivery) compares all-channel and adaptive windows at one placement, reversing the order each pair. The central samples once a second and retries excluded channels after three samples. Simulated reports exercise removal and recovery. Delivery at +8 dBm and the reaction time needed in the room remain unmeasured for this policy.

**Not measured.**

- A Nordic development kit or dongle as a reference pair, so the result does not separate the SuperMini's antenna from the room. It was one pair of boards, one room, and one night, in two sessions under three hours apart, and the placements were measured minutes apart with the boards set down by hand.
- +8 dBm at 1 m, 0 dBm beyond 2 m with line of sight, and any distance beyond 5 m.
- The 7.5 ms fallback's delivery. The instrument's sender queue is sized for 1 ms, so its 7.5 ms control run only shows the interval and latency.
- Two simultaneous LLPM links for the Phase 3 dongle ([#94](https://github.com/flwrenn/hallmark/issues/94)). The [three-board desk check](stage6-llpm/README.md#measure-two-links-at-the-desk) measures interval and delivery separately for each peripheral over at least 10,000 ticks at +8 dBm. The hardware result is still open.
- The link with SAADC scanning active, a battery instead of USB power, a case, and hands on the keys.

**Run output.** [stage6-llpm/results/](stage6-llpm/results/) holds one row per `measure` window for the figures above. The 3000-packet check typed by hand is in its transcript only. The JSON files of every run before the second 3 m set were deleted with the working copy they sat in, and their rows come from the printed output of those runs. That output has the misses per channel for most runs and the spacing of the first misses for 10 windows, and lacks the events per channel and the single ping times.

## Stage Order

```
S1 (1-key) -> S2 (MUX+mag) -> S3 (UART) -> S4 (algos) -> S5 (pins) -> GO
                                S6 (LLPM, parallel) ----------------------+
```

| Stage | Depends On |
|-------|------------|
| 1: Single key ADC | Parts arrive |
| 2: MUX + crosstalk | Stage 1 |
| 3: UART comms | Stage 2 |
| 4: RT + HRM | Stage 1 data + Stage 2 hw |
| 5: Pin audit | Stage 2 |
| 6: LLPM | Just needs 2 SuperMinis |

**All pass -> Phase 1 (PCB design).**
