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
| Keymap | Central | Turns key positions going down and up, and how deep each is pressed, into the HID keyboard reports the host receives. Implemented: basic and modifier keycodes, `KM_S`, `KM_MO`, `KM_TG`, `KC_TRNS` fallthrough, keys that release what they pressed across layer changes, and tap-hold (`KM_TH`, `KM_HRM`), which the Home Row Mod module decides from depth and time. Keys that go down or up while a tap-hold key is undecided wait, then reach the host in order. SOCD pairs: on the layer a `keymap_socd_pairs` entry names, the later key of the pair replaces the earlier one in the report until it goes up, as the SOCD module resolves it. Macros (`KM_MACRO`): a key macro holds its key with its modifiers, and a consumer key holds one consumer usage (HID usage page 0x0C). A keyboard report cannot carry a consumer usage, so each report the keymap returns has it in a field of its own, `consumer`, for the HID module to send in a consumer control report. One-shot modifiers (`KM_OS`, `OS_HYPR`): tapped, the modifier stays held for the next key and ends with it; held, it is a plain modifier; tapped again, it is cancelled. Caps Word (`CW_TOGG`): while on, letters and `-` are sent with Shift; a digit without Shift, Backspace, Delete, and `_` carry the word on; any other key that sends a keyboard usage, and any such key pressed with Ctrl, Alt, or GUI held, turns it off. Modifier, layer, and consumer keys leave it on. Combos: when every position of a `keymap_combos` entry goes down within `KEYMAP_COMBO_TIMEOUT_MS` of the first, the keymap presses the entry's output in place of those keys. A key of a combo pressed alone waits until a key that fits no combo with it, its own release, or the timeout shows it is no chord, and a combo takes its keys before their tap-hold decision counts. Each `keymap_combos` entry names the layers its combo applies on, and the combo chords only while the highest active layer is one of them. A key in no combo of that layer does not wait. The default layout has no combos and no SOCD pairs, so no key waits for a chord. The keymap still handles both, and `keymap_config.c` shows the row that brings one back. `CW_TOGG` and `OS_HYPR` were combo outputs, so the default layout puts neither on a key. No board has run the keymap on real keys. The default build feeds it the real scan through Central, and no board has run that build. A build with `CONFIG_FAKE_SCAN=y` feeds it from the fake scan, which taps base-layer keys and, in its mute check, Mute on the Navigation layer. Unicode (`KM_UC`): a keyboard cannot send a codepoint, so the key types taps the host turns into the character, one tap every `KEYMAP_UC_TAP_MS` through `keymap_tick`, while later keys wait. The keyboard cannot detect the host, so `UC_NEXT` (Numeric layer, top right) cycles the host it types for: macOS, the layout's Right Option shortcut (€ is Right Option+Shift+2 on ABC and U.S.); Linux, Ctrl+Shift+U, hex digits, and Space for IBus or GTK; Windows, WinCompose's Right Alt, U, hex digits, and Enter. The choice is not stored and starts on macOS after every reset. Each host's input method has to be set up to match, and no host has received a sequence from a board. | `keymap.c` |
| Keymap config | Central | Layer arrays, HRM thresholds, hand sets, combos with the layers each applies on, SOCD pairs with the layer each applies on, macros, and how each host types a Unicode key (`keymap_uc_inputs`, `keymap_uc_shortcuts`) as `const` tables. Four layers: Base, Symbols, Navigation, and Numeric. Hold the middle left thumb for Navigation, the middle right thumb for Symbols, and both for Numeric. Every home row Alt holds Left Alt and every one-shot Alt Right Alt, so a host can bind shortcuts, such as a window manager's, to Left Alt with either hand and keep Right Alt for typing characters (macOS Option characters, AltGr). The combo and SOCD tables are empty. Vocabulary (layers, positions, keycodes, action encoding) in `keymap_config.h`. | `keymap_config.c` |
| Packet | All | Inter-half packet: 31 bytes (sync, half id, 18 key depths of 12 bits each, CRC-16/IBM-3740). A packet carries one half's 18 keys as depth above rest, which is at most 4095, the range of the 12-bit ADC. The CRC detects every error of up to 3 flipped bits in a packet. Pack, unpack, and a byte-stream parser that resyncs after garbage or a lost sync byte. The Transport module moves the bytes. | `packet.c` |
| Calibration | Each half | Per-key rest baseline: averaged at boot, then tracked while the key is at rest and held while it is pressed. Turns a reading into depth above rest in ADC counts, so every key shares one set of rapid trigger thresholds. | `calibration.c` |
| HE Scan | Each half | One half's 18-key scan as data: the order of the MUX addresses and the key on each MUX channel. Turns one scan's samples into a reading per key, flips a sensor whose output falls on a press, and passes each reading through Calibration to get depth. It also plans the averaging. The SAADC oversamples correctly only with one channel enabled, so the three MUX outputs are read either as three oversampled bursts per address or as one three-channel conversion repeated and averaged here. One config field picks, and the driver runs either plan the same way. | `he_scan.c` |
| Pipeline | Central | Runs one scan, one value per key position, through Rapid Trigger and Keymap, and hands each report to a callback in the order the host must receive it. A scan enters at one of two steps, so no reading is calibrated twice. `pipeline_scan_depth()` takes depths: each half calibrates its own keys and Merge joins them, so the real scan enters there. The default build of `main.c` gives it the scan `central_scan()` writes. `pipeline_scan()` takes raw readings and calibrates them first. Only the fake scan enters there, in a build with `CONFIG_FAKE_SCAN=y`, and that entry and its calibration thresholds go when the fake scan does. Feeds the Keymap in the order it asks for: the scan's time, then depth samples of the keys still down, then the scan's releases, then its presses. Holds the actuation, release, and rapid trigger thresholds every key shares, which are estimates until Stage 4. | `pipeline.c` |
| Merge | Central | Joins the two halves into one 36-key scan. Keeps the newest packet of each half and writes one depth per key position, the scan `pipeline_scan_depth()` takes. `merge_positions` maps a half and its key number to a keymap position. A half whose newest packet is more than 20 ms old (`MERGE_TIMEOUT_MS`) reads as every key at rest. Rapid Trigger turns that into a release, which the Keymap reports in its usual order, so a key last seen down does not stay held. When the half returns, each of its keys starts from rest: a key still at the actuation depth goes down again, and a shallower one stays up. Lost packets short of the timeout repeat the depths before them. The central's own half takes the same path as the other one. Central calls it in the default build, from the scan thread only. See [Joining the halves](#joining-the-halves). | `merge.c` |
| Handoff | Central | Holds the newest packet of the other half between the interrupt that receives it and the scan thread. `handoff_put()` keeps a packet with its arrival time and replaces a packet that still waits. `handoff_take()` gives each packet to the scan once, with that time. A handoff listens for one half and drops a packet of any other half. Not reentrant, so Central holds a spinlock around each call. See [Joining the halves](#joining-the-halves). | `handoff.c` |
| Boot Report | Central | Packs the usages the Keymap holds into the 8-byte HID boot keyboard report: modifiers, then up to six keys, lowest usage first. With more than six keys held, every key slot reads rollover and the modifiers are still reported. | `boot_report.c` |
| Consumer Report | Central | Packs the consumer usage the Keymap holds (media, brightness, and browser keys) into the 2-byte HID consumer control report: one 16-bit usage, low byte first, 0 for none. A usage above 0x03FF is outside what the report declares and packs as none. A host test fails if a consumer key of the keymap is above it. | `consumer_report.c` |

### Implemented (Zephyr drivers, not host-tested)

| Module | Runs On | Purpose | Source |
|--------|---------|---------|--------|
| Transport | All | Phase 1 UART link between halves. Owns one UART through the async API: sends a packed frame by DMA, and receives by DMA into rotating one-packet buffers whose bytes go to the Packet parser, which calls back with each valid packet from an interrupt. Restarts reception after a line error and counts frames, rejected candidates, line errors, restarts the driver refused, and refused sends. Central receives through it in the default build. Nothing in `firmware/` calls `transport_send()` yet, because the firmware of the other half is not built. The Stage 3 instrument (`prototyping/stage3-uart/`) was its first user. Planned: BLE (Phase 2). | `transport.c` |
| HE Scan driver | Each half | Runs the HE Scan plan on the SAADC registers and the MUX address lines: three CD74HC4051 outputs on AIN0, AIN5, and AIN7, and shared address lines on P0.17, P0.20, and P0.22, the Stage 5 assignment in `firmware/app.overlay`. As in the Stage 2 instrument (`prototyping/stage2-mux/`), the address changes in one OUT register write and the settle delay counts from that write. It polls the SAADC with the CPU awake. The PPI chain (#22) is not built. It owns the SAADC, so the Zephyr ADC driver stays off. Central runs it on the central's own keys in the default build. No board has run it. See [HE Scan: not measured](#he-scan-not-measured). | `he_scan_hw.c` |
| Central | Central | One scan of all 36 key positions. Runs the HE Scan driver on the central's own keys, receives the other half through Transport, and joins the two in Merge. Owns the Merge state, the Handoff and the spinlock around it, and the link on UART0. `CONFIG_CENTRAL_HALF_LEFT`, the default, or `CONFIG_CENTRAL_HALF_RIGHT` says which half the central is. `main.c` calls `central_init()` and `central_scan()` in the default build, and neither in a build with `CONFIG_FAKE_SCAN=y`. `central.c` fails a build whose console is UART0, or whose UART0 is not at the link's 1 Mbaud, unless `CONFIG_FAKE_SCAN=y`. The base board variant with its default console is such a build. No board has run it. See [Joining the halves](#joining-the-halves). | `central.c` |
| HID | Central | USB HID boot keyboard and consumer control, as two interfaces, so that neither report needs a report ID and the keyboard report stays the bare boot report. Owns the USB device: the two HID interfaces and, on the UF2 variant, the CDC ACM console beside them. Queues what the Keymap holds as a Boot Report and a Consumer Report and hands the queue to the host in order. An interface is sent a report only when it differs from the last one the host took there, so a layer key sends nothing. Each report waits until the host has taken the one before it, on either interface, so keyboard and consumer keys reach the host in the order the keymap produced them. An interface the host does not poll is given up on after 100 ms and does not hold up the other one, so a BIOS that polls only the keyboard keeps its keyboard. A burst longer than the 32-state queue loses its oldest states. A host that was away (not enumerated, suspended, or not polling) receives the newest state once it listens again, not what was typed meanwhile. Not handled yet: waking a suspended host, lock LEDs, the idle rate, and NKRO. | `hid.c` |

### HE Scan: not measured

No board has run HE Scan. Host tests cover `he_scan.c`. The driver is compiled, and the default build calls it through Central. Nothing has checked it beyond that.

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
central:  Transport -> Packet -> Handoff -> Merge -> Pipeline (Rapid Trigger, Keymap) -> HID
          HE Scan (the central's own keys) -> Merge
```

- **Depth crosses the link, not the raw reading.** Calibration has one owner, the half, so its baselines sit beside the sensors and survive a packet gap. Depth also gives the central a value that means rest for every key, 0, which no raw reading does. That is what lets Merge release the keys of a half it cannot hear.
- **Packet size.** 31 bytes take 310 us at 1 Mbaud, 10 bits a byte, and leave 690 us of each 1 ms period idle. At 500 kbaud, Stage 3's fallback, a packet takes 620 us and still fits. Sixteen bits a key would make it 40 bytes, 400 us and 800 us.
- **Timeout.** A packet comes every 1 ms, so 20 ms holds a key through 20 lost packets in a row. A stuck key could disturb the 200 ms tap-hold time and a host's key repeat delay, and 20 ms is far below both.

Built, and run on no board:

- **Wiring.** In the default build `main.c` calls `central_scan()` once per scan and gives its depths to `pipeline_scan_depth()`. `central_scan()` runs `he_scan_hw_run()` on the central's own keys and gives Merge the result as a frame of the central's half, stamped with the scan time. It then takes the other half's newest packet from the Handoff and gives it to Merge stamped with its arrival time. `merge_read()` writes the scan. Only the scan thread calls Merge.
- **Handoff.** Transport calls back from two interrupts of one priority. One is the UARTE interrupt. The other is the system timer interrupt, which runs the driver's receive timeout. They never nest, and both can preempt the scan thread. Merge is not reentrant. Central keeps the newest packet of the other half in a Handoff. The interrupt puts each packet there with its arrival time. The scan thread copies the packet out under a spinlock and gives it to `merge_put()`. One packet is enough, because Merge keeps only the newest packet of each half. A FIFO would hold a backlog that Merge discards.
- **Which half is central.** A Kconfig choice, `CONFIG_CENTRAL_HALF_LEFT` or `CONFIG_CENTRAL_HALF_RIGHT`. Left is only the default. The central's own scan enters Merge as that half, and the Handoff listens for the other one. A packet that carries the central's own half id means both boards were built as the same half. The Handoff drops it, so the other half then reads as silent.
- **Scan period.** `main.c` scans on an absolute 1 ms schedule, as the Stage 3 peripheral sends. The scan time is part of the period. `k_msleep(1)` after each scan gave a period of 1 ms plus the scan time. A scan that overruns its slot leaves the next deadline in the past. `k_sleep()` then still blocks until the system timer next fires, so other threads run before the overdue scan. No slot is skipped.

A throwaway prototype compared this handoff with five others before it was built. It compiled each one for the Cortex-M4 with the firmware's flags, ran the machine code in an emulator, and fired the interrupt before every instruction of one scan. "Masked" counts the instructions that run with interrupts off.

| Handoff | Wrong scans | Masked | Notes |
|---------|-------------|--------|-------|
| Interrupt calls `merge_put()`, no guard | 156 of 836 | 0 | A scan mixes two packets, or loses the newest one |
| FIFO of stamped packets, drained each scan | 0 of 1006 | 27 | 176 bytes for 4 entries, and one more copy per packet |
| Newest packet, copied out under a lock | 0 of 976 | 11 | 48 bytes. The one built. |
| Newest packet, no lock, guarded by a change counter | 11 of 982 | 0 | At `-Os` the compiler moves the copy out of the retry loop |
| The same, with the whole packet `volatile` | 0 of 1188 | 0 | 119 instructions in the interrupt, against 46 |
| Interrupt calls `merge_put()`, thread locks around Merge | 0 of 846 | 417 | No new state, and two contexts share Merge |

These are instruction counts from an emulator, not times from a board. They are the prototype's counts, not the firmware's. The prototype was thrown away and is not in the repository, and neither is the check below. The same check then ran on `handoff.c` and `merge.c` as built here, called in the order `central_scan()` calls them. It gave no wrong scan in 1062 interrupt points, and 76 wrong scans in 1052 with the lock taken out. With the lock, 55 instructions run with interrupts off when a packet waits, and the UF2 build's disassembly shows 13 when none does. `handoff_take()` is a call into `handoff.c`, and it copies the packet in a loop. The check covers the two pure C modules. It does not run `central.c`, the spinlock, or the UART driver.

Not built or not measured:

- **The other half.** The firmware of the half that is not the central is not built. That half runs HE Scan, Packet, and Transport on a loop of its own, and nothing in `firmware/` does. Until it exists, a central hears nothing on the link, and Merge reads the other half's keys at rest.
- **The time interrupts are off.** `central_scan()` and the Transport callback each turn interrupts off around one Handoff call. The time that takes on the nRF52840 is not measured.
- **The scan period and its jitter.** No board has run the schedule. `he_scan_hw_run()` blocks for the scan. Whether 18 keys fit Stage 2's 500 us budget is open (#21), and the time the Pipeline takes on the nRF52840 is not measured.
- **The real scan on a board with no sensors.** The SAADC inputs float there. What the default build then sends to the host is not known. Build such a board with `CONFIG_FAKE_SCAN=y`.
- **The base variant's UART0.** On `supermini_nrf52840/nrf52840` the console and the link would share UART0, so with its default console that variant builds only with `CONFIG_FAKE_SCAN=y`. Moving its console is conflict 2 of Stage 5 in [prototyping/README.md](../prototyping/README.md), and it is not done. A build that moves the console to RTT and applies the UF2 variant's overlay on the command line links ([setup.md](setup.md), section 6), and no board has run it.
- **The link at 31 bytes.** No board has sent this packet. Packet loss and latency are Stage 3's rows (#26, #28), and its instrument now sends this packet.
- **The timeout.** 20 ms has no measurement behind it. Stage 3's `max_gap_us` on a healthy link is the number to hold it against, and BLE (Phase 2) will have gaps of its own.
- **CRC time.** The CRC runs over 29 bytes in the interrupt that delivers each packet. Its cost on the nRF52840 is not measured.
- **The right half's key order.** Merge takes either half from either source. A right half whose PCB mirrors the left one gets its own `he_scan_key_map`, not a second position table. `he_scan_key_map` is one table today, so both halves scan with the same map.

### Stand-ins

| Module | Runs On | Purpose | Source |
|--------|---------|---------|--------|
| Fake Scan | Central | Stands in for the keys of both halves in a build with `CONFIG_FAKE_SCAN=y`. The default build does not call it. It is for a board with nothing wired to it, where the real scan would read floating inputs. Makes up the raw readings of a scan, so `main.c` runs the Pipeline and HID with no sensor, no MUX, and no second half: every 5 seconds it taps the positions that spell `hallmark ` on the base layer. Built with `CONFIG_FAKE_SCAN_MUTE_CHECK=y` as well, it then holds the Navigation layer key and taps Mute twice, half a second apart, which checks the consumer control report on a bench and leaves the host's sound as it was. Without that option the fake scan only types. Pure C, host-tested through the Pipeline, Boot Report, and Consumer Report, and kept out of the algorithm library. | `fake_scan.c` |

`main.c` only wires the chain. In the default build each scan comes from `central_scan()` and goes to `pipeline_scan_depth()`, and its reports go to HID. In a build with `CONFIG_FAKE_SCAN=y`, `fake_scan_read()` and `pipeline_scan()` take their place, and `main.c` never calls `central_init()`, so the build starts no scan of real keys and no link. Both chains compile in every build, and the linker keeps only the one `main.c` calls.

### Planned

| Module | Runs On | Purpose |
|--------|---------|---------|
| Power Manager | Each half | Adaptive scan rate, deep sleep, battery monitoring |
