# Firmware

## Technology Choices

| Choice | Why |
|--------|-----|
| nRF Connect SDK | Provides Zephyr, BLE stack (SoftDevice Controller with LLPM), USB HID, DFU, and power management out of the box for the nRF52840. |
| Zephyr RTOS | Hardware abstraction via devicetree (no hardcoded pins), built-in drivers for SAADC/GPIO/UART/USB, and the kernel handles threading and power states. |
| CAF (Common Application Framework) | Event-driven module system from Nordic's nRF Desktop reference. Modules communicate via typed events instead of direct function calls -- keeps things decoupled. |
| PPI (Programmable Peripheral Interconnect) | nRF52840 hardware automation chains timer -> GPIO (MUX select) -> SAADC -> DMA -> RAM. CPU sleeps during the entire 18-key scan. |
| C11 | Zephyr defaults to C99; `CONFIG_STD_C11=y` in `firmware/prj.conf` selects C11 to match the host tests (`CMAKE_C_STANDARD 11`). |

## Modules

"Central" = whichever device is connected to the PC and runs the logic. In Phase 1 that's one of the keyboard halves (USB to PC). In Phase 3 it's the XIAO dongle. The module code doesn't change -- it just runs on a different device.

### Implemented (algorithm cores, pure C, no RTOS deps)

| Module | Runs On | Purpose | Source |
|--------|---------|---------|--------|
| Rapid Trigger | Central | Per-key actuation via direction reversal FSM | `rapid_trigger.c` |
| Home Row Mod | Central | Depth + time hybrid tap/hold decision | `home_row_mod.c` |
| SOCD | Central | Last-input-wins opposing key resolution | `socd.c` |
| Keymap | Central | Turns key positions going down and up, and how deep each is pressed, into the HID keyboard reports the host receives. Implemented: basic and modifier keycodes, `KM_S`, `KM_MO`, `KM_TG`, `KC_TRNS` fallthrough, keys that release what they pressed across layer changes, and tap-hold (`KM_TH`, `KM_HRM`), which the Home Row Mod module decides from depth and time. Keys that go down or up while a tap-hold key is undecided wait, then reach the host in order. SOCD pairs: on the layer a `keymap_socd_pairs` entry names, the later key of the pair replaces the earlier one in the report until it goes up, as the SOCD module resolves it. Macros (`KM_MACRO`): a key macro holds its key with its modifiers, and a consumer key holds one consumer usage (HID usage page 0x0C). A keyboard report cannot carry a consumer usage, so each report the keymap returns has it in a field of its own, `consumer`, for the HID module to send in a consumer control report. One-shot modifiers (`KM_OS`, `OS_HYPR`): tapped, the modifier stays held for the next key and ends with it; held, it is a plain modifier; tapped again, it is cancelled. Caps Word (`CW_TOGG`): while on, letters and `-` are sent with Shift; a digit without Shift, Backspace, Delete, and `_` carry the word on; any other key that sends a keyboard usage, and any such key pressed with Ctrl, Alt, or GUI held, turns it off. Modifier, layer, and consumer keys leave it on. Combos: when every position of a `keymap_combos` entry goes down within `KEYMAP_COMBO_TIMEOUT_MS` of the first, the keymap presses the entry's output in place of those keys. A key of a combo pressed alone waits until a key that fits no combo with it, its own release, or the timeout shows it is no chord, and a combo takes its keys before their tap-hold decision counts. Each `keymap_combos` entry names the layers its combo applies on, and the combo chords only while the highest active layer is one of them. A key in no combo of that layer does not wait. The default layout has no combos and no SOCD pairs, so no key waits for a chord. The keymap still handles both, and `keymap_config.c` shows the row that brings one back. `CW_TOGG` and `OS_HYPR` were combo outputs, so the default layout puts neither on a key. No board has run the keymap on real keys: `main.c` feeds it from the fake scan, which taps base-layer keys and, in its opt-in mute check, Mute on the Navigation layer. Unicode (`KM_UC`): a keyboard cannot send a codepoint, so the key types taps the host turns into the character, one tap every `KEYMAP_UC_TAP_MS` through `keymap_tick`, while later keys wait. The keyboard cannot detect the host, so `UC_NEXT` (Numeric layer, top right) cycles the host it types for: macOS, the layout's Right Option shortcut (€ is Right Option+Shift+2 on ABC and U.S.); Linux, Ctrl+Shift+U, hex digits, and Space for IBus or GTK; Windows, WinCompose's Right Alt, U, hex digits, and Enter. The choice is not stored and starts on macOS after every reset. Each host's input method has to be set up to match, and no host has received a sequence from a board. | `keymap.c` |
| Keymap config | Central | Layer arrays, HRM thresholds, hand sets, combos with the layers each applies on, SOCD pairs with the layer each applies on, macros, and how each host types a Unicode key (`keymap_uc_inputs`, `keymap_uc_shortcuts`) as `const` tables. Four layers: Base, Symbols, Navigation, and Numeric. Hold the middle left thumb for Navigation, the middle right thumb for Symbols, and both for Numeric. Every home row Alt holds Left Alt and every one-shot Alt Right Alt, so a host can bind shortcuts, such as a window manager's, to Left Alt with either hand and keep Right Alt for typing characters (macOS Option characters, AltGr). The combo and SOCD tables are empty. Vocabulary (layers, positions, keycodes, action encoding) in `keymap_config.h`. | `keymap_config.c` |
| Packet | All | Inter-half packet: 31 bytes (sync, half id, 18 key depths of 12 bits each, CRC-16/IBM-3740). A packet carries one half's 18 keys as depth above rest, which is at most 4095, the range of the 12-bit ADC. The CRC detects every error of up to 3 flipped bits in a packet. Pack, unpack, and a byte-stream parser that resyncs after garbage or a lost sync byte. The Transport module moves the bytes. | `packet.c` |
| Calibration | Each half | Per-key rest baseline: averaged at boot, then tracked while the key is at rest and held while it is pressed. Turns a reading into depth above rest in ADC counts, so every key shares one set of rapid trigger thresholds. | `calibration.c` |
| HE Scan | Each half | One half's 18-key scan as data: the order of the MUX addresses and the key on each MUX channel. Turns one scan's samples into a reading per key, flips a sensor whose output falls on a press, and passes each reading through Calibration to get depth. It also plans the averaging. The SAADC oversamples correctly only with one channel enabled, so the three MUX outputs are read either as three oversampled bursts per address or as one three-channel conversion repeated and averaged here. One config field picks, and the driver runs either plan the same way. | `he_scan.c` |
| Pipeline | Central | Runs one scan, one value per key position, through Rapid Trigger and Keymap, and hands each report to a callback in the order the host must receive it. A scan enters at one of two steps, so no reading is calibrated twice. `pipeline_scan_depth()` takes depths: each half calibrates its own keys and Merge joins them, so the real scan enters there. `pipeline_scan()` takes raw readings and calibrates them first. Only the fake scan enters there, and that entry and its calibration thresholds go when the fake scan does. Feeds the Keymap in the order it asks for: the scan's time, then depth samples of the keys still down, then the scan's releases, then its presses. Holds the actuation, release, and rapid trigger thresholds every key shares, which are estimates until Stage 4. | `pipeline.c` |
| Merge | Central | Joins the two halves into one 36-key scan. Keeps the newest packet of each half and writes one depth per key position, the scan `pipeline_scan_depth()` takes. `merge_positions` maps a half and its key number to a keymap position. A half whose newest packet is more than 20 ms old (`MERGE_TIMEOUT_MS`) reads as every key at rest. Rapid Trigger turns that into a release, which the Keymap reports in its usual order, so a key last seen down does not stay held. When the half returns, each of its keys starts from rest: a key still at the actuation depth goes down again, and a shallower one stays up. Lost packets short of the timeout repeat the depths before them. The central's own half takes the same path as the other one. Built into the firmware but not wired into `main.c` yet. See [Joining the halves](#joining-the-halves). | `merge.c` |
| Boot Report | Central | Packs the usages the Keymap holds into the 8-byte HID boot keyboard report: modifiers, then up to six keys, lowest usage first. With more than six keys held, every key slot reads rollover and the modifiers are still reported. | `boot_report.c` |
| Consumer Report | Central | Packs the consumer usage the Keymap holds (media, brightness, and browser keys) into the 2-byte HID consumer control report: one 16-bit usage, low byte first, 0 for none. A usage above 0x03FF is outside what the report declares and packs as none. A host test fails if a consumer key of the keymap is above it. | `consumer_report.c` |

### Implemented (Zephyr drivers, not host-tested)

| Module | Runs On | Purpose | Source |
|--------|---------|---------|--------|
| Transport | All | Phase 1 UART link between halves. Owns one UART through the async API: sends a packed frame by DMA, and receives by DMA into rotating one-packet buffers whose bytes go to the Packet parser, which calls back with each valid packet from the UART interrupt. Restarts reception after a line error and counts frames, rejected candidates, line errors, restarts the driver refused, and refused sends. Built into the firmware but not wired into `main.c` yet; the Stage 3 instrument (`prototyping/stage3-uart/`) is its first user. Planned: BLE (Phase 2). | `transport.c` |
| HE Scan driver | Each half | Runs the HE Scan plan on the SAADC registers and the MUX address lines: three CD74HC4051 outputs on AIN0, AIN5, and AIN7, and shared address lines on P0.17, P0.20, and P0.22, the Stage 5 assignment in `firmware/app.overlay`. As in the Stage 2 instrument (`prototyping/stage2-mux/`), the address changes in one OUT register write and the settle delay counts from that write. It polls the SAADC with the CPU awake. The PPI chain (#22) is not built. It owns the SAADC, so the Zephyr ADC driver stays off. Built into the firmware but not wired into `main.c` yet. No board has run it. See [HE Scan: not measured](#he-scan-not-measured). | `he_scan_hw.c` |
| HID | Central | USB HID boot keyboard and consumer control, as two interfaces, so that neither report needs a report ID and the keyboard report stays the bare boot report. Owns the USB device: the two HID interfaces and, on the UF2 variant, the CDC ACM console beside them. Queues what the Keymap holds as a Boot Report and a Consumer Report and hands the queue to the host in order. An interface is sent a report only when it differs from the last one the host took there, so a layer key sends nothing. Each report waits until the host has taken the one before it, on either interface, so keyboard and consumer keys reach the host in the order the keymap produced them. An interface the host does not poll is given up on after 100 ms and does not hold up the other one, so a BIOS that polls only the keyboard keeps its keyboard. A burst longer than the 32-state queue loses its oldest states. A host that was away (not enumerated, suspended, or not polling) receives the newest state once it listens again, not what was typed meanwhile. Not handled yet: waking a suspended host, lock LEDs, the idle rate, and NKRO. | `hid.c` |

### HE Scan: not measured

No board has run HE Scan. Host tests cover `he_scan.c`. The driver is compiled and nothing more.

- **Averaging.** The default is 4x bursts on one input at a time. Stage 1 measured that setting's noise on a single input, and Stage 2's scan-time arithmetic models it. A three-channel scan averaged in software has no measurement behind it. Stage 2's result picks. Its answer goes into `averaging` and `samples_log2` in `he_scan_default_config`.
- **Settle delay and acquisition time.** The defaults, 10 us and 3 us, are placeholders until Stage 2's `settle` sweep.
- **Scan time.** `he_scan_hw_run()` returns it. Whether 18 keys fit Stage 2's 500 us budget is open (#21).
- **AIN5 and AIN7.** Stage 2 wires one MUX on AIN0.
- **Changing the SAADC input between bursts.** The burst plan points SAADC channel 0 at the next MUX output while the SAADC stays enabled. The Stage 2 instrument never changes its input.
- **Sensor polarity.** `polarity` assumes that the A1304 output rises on a press. Stage 1 with a sensor decides.
- **Key map.** `he_scan_key_map` is a placeholder until the PCB is routed. A right half whose PCB mirrors the left one needs a map of its own.
- **Calibration settings.** They are the fixture values from `tests/calibration/`, not tuned ones.
- **Interrupts.** The driver turns interrupts off for one address step at a time. What that costs the UART link and USB is not measured, and neither is BLE with scanning active.

### Joining the halves

Each half scans and calibrates its own 18 keys. The central joins them and runs everything after that.

```
half:     HE Scan (reading, Calibration, depth) -> Packet -> Transport
central:  Transport -> Packet -> Merge -> Pipeline (Rapid Trigger, Keymap) -> HID
```

- **Depth crosses the link, not the raw reading.** Calibration has one owner, the half, so its baselines sit beside the sensors and survive a packet gap. Depth also gives the central a value that means rest for every key, 0, which no raw reading does. That is what lets Merge release the keys of a half it cannot hear.
- **Packet size.** 31 bytes take 310 us at 1 Mbaud, 10 bits a byte, and leave 690 us of each 1 ms period idle. At 500 kbaud, Stage 3's fallback, a packet takes 620 us and still fits. Sixteen bits a key would make it 40 bytes, 400 us and 800 us.
- **Timeout.** A packet comes every 1 ms, so 20 ms holds a key through 20 lost packets in a row. A stuck key could disturb the 200 ms tap-hold time and a host's key repeat delay, and 20 ms is far below both.

Not built or not measured:

- **Wiring.** `main.c` still runs the fake scan. Nothing calls `merge_put()` outside the host tests. The Transport delivers packets in the UART interrupt and Merge is not reentrant, so the wiring needs a handoff from the interrupt to the scan thread.
- **The link at 31 bytes.** No board has sent this packet. Packet loss and latency are Stage 3's rows (#26, #28), and its instrument now sends this packet.
- **The timeout.** 20 ms has no measurement behind it. Stage 3's `max_gap_us` on a healthy link is the number to hold it against, and BLE (Phase 2) will have gaps of its own.
- **CRC time.** The CRC runs over 29 bytes in the UART interrupt for every packet. Its cost on the nRF52840 is not measured.
- **Which half is central, and the right half's key order.** Merge takes either half from either source. A right half whose PCB mirrors the left one gets its own `he_scan_key_map`, not a second position table.

### Stand-ins

| Module | Runs On | Purpose | Source |
|--------|---------|---------|--------|
| Fake Scan | Central | Stands in for HE Scan until `main.c` wires it. Makes up the raw readings of a scan, so `main.c` runs the whole chain before a sensor is wired: every 5 seconds it taps the positions that spell `hallmark ` on the base layer. Built with `CONFIG_FAKE_SCAN_MUTE_CHECK=y`, it then holds the Navigation layer key and taps Mute twice, half a second apart, which checks the consumer control report on a bench and leaves the host's sound as it was. The default build only types. Pure C, host-tested through the Pipeline, Boot Report, and Consumer Report, and kept out of the algorithm library. | `fake_scan.c` |

`main.c` only wires the chain. Each scan's readings go to the Pipeline, and its reports go to HID. When HE Scan is wired in, `fake_scan_read()` and `pipeline_scan()` give way to `merge_read()` and `pipeline_scan_depth()`.

### Planned

| Module | Runs On | Purpose |
|--------|---------|---------|
| Power Manager | Each half | Adaptive scan rate, deep sleep, battery monitoring |
