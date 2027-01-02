# Hallmark

Wireless Hall Effect 36-key split keyboard. Analog sensing, rapid trigger, depth-based home row mods, 1ms LLPM wireless.

**Status:** `dev` has the firmware of both halves for Phase 1. The default build is the central: it scans its own half's sensors, receives the other half over UART, and sends USB keyboard reports. A build with `CONFIG_ROLE_PERIPHERAL=y` is the other half: it scans its sensors and sends them over UART. A build with `CONFIG_FAKE_SCAN=y` supplies the readings from a fake scan, for a board with nothing wired to it. A build of both halves with `CONFIG_LINK_RADIO=y` replaces the UART with an encrypted Bluetooth link for Phase 2. Of these, only the Bluetooth link has run on boards. Two bare SuperMinis, with made-up keys in place of the sensors, typed over it on a Mac. On the bench, the [Stage 6](prototyping/README.md#stage-6-llpm-wireless-parallel) app ran LLPM between two SuperMinis at a true 1 ms interval, but no placement held 99.9% packet delivery in every window.

## Current Blockers

- The faulty soldering iron still cannot melt lead-free solder. SMD-to-DIP adapter assembly and the bench stages that need those adapters remain blocked.

## Specs

| | |
|---|---|
| Layout | Chocofi 36-key (5x3+3 per half), MX hotswap |
| Switch | Owlab Ti HE 40g |
| Sensor | Allegro A1304, 1 per key |
| MCU | nRF52840 (SuperMini) |
| MUX | 3x CD74HC4051 per half |
| Wireless | BLE LLPM 1ms via XIAO nRF52840 dongle |
| Battery | 703040 LiPo 750mAh per half |

## Repository Structure

```
hallmark/
├── boards/              # Zephyr board definitions (SuperMini nRF52840)
├── docs/
│   ├── setup.md         # Dev environment setup (NCS, toolchain, build, flash)
│   ├── architecture.md  # System design, components, block diagram
│   ├── phases.md        # Development phases post-prototyping
│   ├── firmware.md      # Technology choices and modules
│   ├── hall-effect.md   # Sensor/switch specs, ADC, design considerations
│   ├── components.md    # Bill of materials
│   ├── references.md    # Datasheets and links
│   └── glossary.md      # Acronyms and terms
├── firmware/            # Zephyr application (C)
├── tests/               # Host-native unit tests (Unity, CTest)
├── hardware/
│   ├── pcb/             # PCB design (KiCad)
│   └── case/            # Case design files
├── prototyping/         # 6-stage breadboard validation plan
│   ├── link-test/       # Test of the radio link on two bare boards, and its host script
│   ├── stage1-adc/      # Stage 1 SAADC measurement app and host script
│   ├── stage2-mux/      # Stage 2 MUX scan measurement app and host script
│   ├── stage3-uart/     # Stage 3 UART link measurement app and host script
│   ├── stage4-replay/   # Stage 4 grading: recordings replayed through the firmware's C
│   └── stage6-llpm/     # Stage 6 LLPM link measurement app and host script
└── images/              # Photos, renders, diagrams
```

## Docs

- [Setup](docs/setup.md) -- dev environment setup (NCS, toolchain, build, flash)
- [Architecture](docs/architecture.md) -- system design, components, block diagram
- [Phases](docs/phases.md) -- development phases post-prototyping
- [Firmware](docs/firmware.md) -- technology choices and modules
- [Hall Effect](docs/hall-effect.md) -- sensor/switch specs, ADC, design considerations
- [Components](docs/components.md) -- bill of materials
- [Prototyping](prototyping/README.md) -- 6-stage validation plan with pass/fail criteria
- [References](docs/references.md) -- datasheets and links
- [Glossary](docs/glossary.md) -- acronyms and terms

See [GitHub Issues](../../issues) for task tracking and progress.

## License

- Everything outside `hardware/` -- [Apache License 2.0](LICENSE), with the one exception below
- Hardware design files under `hardware/` -- [CERN-OHL-P v2](hardware/LICENSE)
- The nine files in `prototyping/stage6-llpm/` that are ported from a Nordic sample -- [Nordic 5-Clause](prototyping/stage6-llpm/LICENSE). That file lists them, and they may only be used with a Nordic chip. The rest of that directory is Apache-2.0.

The SuperMini board definition is adapted from Zephyr's Pro Micro nRF52840 board, and its files carry Zephyr's copyright notices. The nRF Connect SDK that the firmware builds against keeps its own licenses.
