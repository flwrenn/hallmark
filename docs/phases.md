# Development Phases

Post-prototyping phases. Prototyping stages are documented in [prototyping/README.md](../prototyping/README.md).

## Phase 1: Wired

Both halves connected via TRRS cable, one half USB to PC.

The firmware of both halves is merged into `dev`. The default build is the central. It scans its own half's Hall sensors, receives the other half over UART, and sends USB keyboard reports. A build with `CONFIG_ROLE_PERIPHERAL=y` is the other half. It scans its Hall sensors and sends them over UART. A build with `CONFIG_FAKE_SCAN=y` supplies the readings from a fake scan, for a board with nothing wired to it. None of these builds has run on a board, and soldering still blocks the bench stages that need adapter assembly.

- PCB design in KiCad, fabrication via JLCPCB
- 3D printed case (prototype enclosure)
- Port firmware from breadboard to final PCB
- UART transport between halves
- USB HID to PC

## Phase 2: Wireless Split

Peripheral half wireless, central half still USB to PC.

[Stage 6](../prototyping/README.md#stage-6-llpm-wireless-parallel) of the prototyping plan ran LLPM between two SuperMinis at a true 1 ms interval, but no placement held 99.9% packet delivery in every window. The Stage 6 app can now change the link's channels while it runs, to avoid interference. Whether that raises delivery is not measured yet ([#95](https://github.com/flwrenn/hallmark/issues/95)).

The firmware has the link. A build of both halves with `CONFIG_LINK_RADIO=y` sends the peripheral's keys over LLPM, encrypted, and the cable stays the default. Two bare boards have run it with made-up keys and typed on a Mac. [The radio link](firmware.md#the-radio-link) says how it works and what is not measured. The choice of channels is not in it.

- BLE transport replacing UART
- LLPM for low-latency connection
- Power management, battery life optimization

## Phase 3: Full Wireless

Both halves wireless. XIAO nRF52840 dongle to PC.

- Dongle firmware
- Dual LLPM connections
- Wired USB fallback
- OTA firmware updates (DFU over BLE)

## Phase 4: Metal Case

Replace 3D printed case with CNC machined aluminum.

- CAD modeling based on Phase 1 case dimensions
- Antenna window or cutout for BLE signal (aluminum blocks RF)
- Material and finish selection (anodizing, bead blasting)
- CNC fabrication
