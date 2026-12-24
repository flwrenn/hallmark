# System Architecture

Hall Effect 36-key split keyboard with analog sensing.

## Target Components

| | |
|---|---|
| Layout | Chocofi 36-key (5x3+3 per half), MX hotswap |
| Switch | Owlab Ti HE 40g (3.4mm travel) |
| Sensor | Allegro A1304 (SOT-23), 1 per key |
| MCU | nRF52840 on a SuperMini or a bare chip, open in [#37](https://github.com/flwrenn/hallmark/issues/37). On paper, the [Stage 5 pin audit](../prototyping/README.md#stage-5-pin-audit) fits one half on a SuperMini. |
| MUX | 3x CD74HC4051 per half (18 keys -> 3 ADC channels) |
| Wireless | BLE, dongle = XIAO nRF52840 |

## Block Diagram

Each half scans and calibrates its own keys. A half that is not the central sends each key's depth above rest to the central. The central merges the two halves into one 36-key scan, and all logic (rapid trigger, HRM, SOCD, keymap, HID) runs there. In Phase 1 the central is one of the halves, and in Phase 3 it is the dongle. [Joining the halves](firmware.md#joining-the-halves) names the firmware modules on each side.

### Phase 1: Wired

The firmware on `dev` builds this layout. The TRRS cable carries the UART link and powers the peripheral. The default builds make the left half the central, and [setup.md](setup.md#6-build-the-firmware) shows how to swap the halves.

```
LEFT HALF (central)                     RIGHT HALF (peripheral)
18x Owlab Ti HE + A1304 + 3x MUX        18x Owlab Ti HE + A1304 + 3x MUX
nRF52840 <------ UART over TRRS ------- nRF52840
    | USB HID
   PC
```

### Phase 3: Full Wireless

Phase 3 is the target. Phase 2, in [phases.md](phases.md), replaces the cable with BLE and keeps the central on USB.

```
LEFT HALF                               RIGHT HALF
18x Owlab Ti HE + A1304 + 3x MUX       18x Owlab Ti HE + A1304 + 3x MUX
nRF52840                                nRF52840
         |                                       |
         +------------>  DONGLE (XIAO)  <--------+
                            | USB HID
                           PC
```
