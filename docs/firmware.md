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
| Keymap | Central | Turns key positions going down and up, and how deep each is pressed, into the HID keyboard reports the host receives. Implemented: basic and modifier keycodes, `KM_S`, `KM_MO`, `KM_TG`, `KC_TRNS` fallthrough, keys that release what they pressed across layer changes, and tap-hold (`KM_TH`, `KM_HRM`), which the Home Row Mod module decides from depth and time. Keys that go down or up while a tap-hold key is undecided wait, then reach the host in order. SOCD pairs: on the Gaming layer, the later key of a `keymap_socd_pairs` pair replaces the earlier one in the report until it goes up, as the SOCD module resolves it. Macros (`KM_MACRO`): a key macro holds its key with its modifiers, and a consumer key holds one consumer usage (HID usage page 0x0C). A keyboard report cannot carry a consumer usage, so each report the keymap returns has it in a field of its own, `consumer`, for the HID module to send in a consumer control report. One-shot modifiers (`KM_OS`, `OS_HYPR`): tapped, the modifier stays held for the next key and ends with it; held, it is a plain modifier; tapped again, it is cancelled. Caps Word (`CW_TOGG`): while on, letters and `-` are sent with Shift; a digit without Shift, Backspace, Delete, and `_` carry the word on; any other key that sends a keyboard usage, and any such key pressed with Ctrl, Alt, or GUI held, turns it off. Modifier, layer, and consumer keys leave it on. Combos: when every position of a `keymap_combos` entry goes down within `KEYMAP_COMBO_TIMEOUT_MS` of the first, the keymap presses the entry's output in place of those keys. A key of a combo pressed alone waits until a key that fits no combo with it, its own release, or the timeout shows it is no chord, and a combo takes its keys before their tap-hold decision counts. Combos apply on every layer, which defeats the Gaming layer's SOCD pairs (W and S send Tab): #120 has to land before the keymap is wired into `main.c`. Not handled: Unicode (`KM_UC`), which holds nothing, because typing a codepoint depends on the host's input method. | `keymap.c` |
| Keymap config | Central | Layer arrays, HRM thresholds, hand sets, combos, SOCD pairs, and macros as `const` tables. Vocabulary (layers, positions, keycodes, action encoding) in `keymap_config.h`. | `keymap_config.c` |
| Packet | All | Inter-half packet: 15 bytes (sync, half id, 6x16-bit positions, CRC-8/SMBUS). Pack, unpack, and a byte-stream parser that resyncs after garbage or a lost sync byte. The Transport module moves the bytes. | `packet.c` |
| Calibration | Each half | Per-key rest baseline: averaged at boot, then tracked while the key is at rest and held while it is pressed. Turns a reading into depth above rest in ADC counts, so every key shares one set of rapid trigger thresholds. | `calibration.c` |

### Implemented (Zephyr drivers, not host-tested)

| Module | Runs On | Purpose | Source |
|--------|---------|---------|--------|
| Transport | All | Phase 1 UART link between halves. Owns one UART through the async API: sends a packed frame by DMA, and receives by DMA into rotating one-packet buffers whose bytes go to the Packet parser, which calls back with each valid packet from the UART interrupt. Restarts reception after a line error and counts frames, rejected candidates, line errors, restarts the driver refused, and refused sends. Built into the firmware but not wired into `main.c` yet; the Stage 3 instrument (`prototyping/stage3-uart/`) is its first user. Planned: BLE (Phase 2). | `transport.c` |

### Planned

| Module | Runs On | Purpose |
|--------|---------|---------|
| HE Scan | Each half | SAADC + MUX scanning, calibration offsets |
| Power Manager | Each half | Adaptive scan rate, deep sleep, battery monitoring |
