# Glossary

| Term | Meaning |
|------|---------|
| ADC | Analog-to-Digital Converter. Converts analog sensor voltage to a digital value. |
| AIN | Analog Input. The SAADC reads the nRF52840's eight analog pins, AIN0 to AIN7. |
| BLE | Bluetooth Low Energy. Wireless protocol used for keyboard-to-dongle communication. |
| CAF | Common Application Framework. Event-driven module system from Nordic's nRF Desktop. |
| CDC ACM | Communications Device Class, Abstract Control Model. The USB class for a virtual serial port. The UF2 variant's log console uses it. |
| CRC | Cyclic Redundancy Check. Error-detection code for verifying data integrity. |
| DFU | Device Firmware Update. Flashing new firmware over USB or BLE. |
| DIP | Dual In-line Package. Through-hole component package that fits breadboards. |
| DMA | Direct Memory Access. Hardware moves data to RAM without CPU involvement. |
| DSA | DSA profile keycap. Uniform, non-sculpted keycap shape. |
| DTS | Devicetree Source. Zephyr's hardware description format (pin assignments, peripherals). |
| FSM | Finite State Machine. Code pattern used for rapid trigger logic (IDLE/ACTIVE/RELEASING). |
| GATT | Generic Attribute Profile. BLE protocol layer for sending structured data (HID reports). |
| GPIO | General Purpose Input/Output. Digital pins on the MCU. |
| HE | Hall Effect. A Hall sensor's output voltage follows the magnetic field, so each key's magnet gives a voltage that tracks the key's depth. |
| HID | Human Interface Device. USB/BLE protocol for keyboards, mice, etc. |
| HRM | Home Row Mod. Dual-function keys: tap for the letter, hold for the modifier. Past its hold depth, the key is the modifier for a key tapped by the other hand. |
| JST | JST connector. Small wire-to-board connector, used here for battery (PH 2.0 size). |
| LDO | Low-Dropout Regulator. A linear voltage regulator. On the SuperMini, P0.13 turns on the LDO that feeds the VCC pin. |
| LiPo | Lithium Polymer battery. Rechargeable battery used in each half. |
| LLPM | Low Latency Packet Mode. Nordic proprietary BLE extension for 1ms connection intervals. |
| MCU | Microcontroller Unit. The chip that runs firmware. Here, the nRF52840. |
| MUX | Multiplexer. Routes multiple sensor inputs to a single ADC channel by switching between them. |
| NCS | nRF Connect SDK. Nordic's SDK for the nRF52840, built on Zephyr. |
| NKRO | N-Key Rollover. A report that carries every held key, however many. The firmware sends the 6KRO boot report instead. |
| OTA | Over-The-Air. Wireless firmware updates via BLE. |
| PCB | Printed Circuit Board. |
| PHY | Physical Layer. The modulation and bit rate of a radio link. Stage 6 uses BLE's LE 2M PHY, at 2 Mbit/s. |
| PPI | Programmable Peripheral Interconnect. nRF52840 hardware that chains peripherals (timer -> GPIO -> ADC) without CPU. |
| PS | Product Specification. Nordic's datasheet for the nRF52840. |
| RSSI | Received Signal Strength Indicator. The power of a received radio signal, in dBm. A value closer to 0 is stronger. |
| RT | Rapid Trigger. A key first presses at the actuation depth. Then it releases as soon as it rises by a set distance, and presses again as soon as it falls by that distance. It returns to rest once it rises past the release depth. A key that holds a modifier or a layer, or that waits for a tap-hold decision, is released only once it is back at the actuation depth. A home row key short of its hold depth is still released by a rise, but only while it is undecided, no other key waits ahead of it, and no combo can still take it. |
| RTT | Real-Time Transfer. SEGGER debug protocol for log output from the MCU. |
| SAADC | Successive Approximation ADC. The specific ADC peripheral on the nRF52840. |
| SMD | Surface Mount Device. Components soldered flat onto a PCB, not through holes. Needs adapters for breadboard use. |
| SOCD | Simultaneous Opposing Cardinal Directions. When left+right or up+down are pressed at the same time. |
| SOIC | Small Outline Integrated Circuit. SMD package type (e.g., SOIC-16 for the MUX). |
| SOT | Small Outline Transistor. SMD package type (e.g., SOT-23 for the A1304 sensor). |
| TRRS | Tip-Ring-Ring-Sleeve. 3.5mm audio-style jack used for wired split communication (TX/RX/VCC/GND). |
| UART | Universal Asynchronous Receiver-Transmitter. Serial communication between the two halves over TRRS. |
| UF2 | USB Flashing Format. The board's bootloader flashes a `.uf2` file copied to its USB drive. The board's UF2 variant builds for that bootloader. |
| UICR | User Information Configuration Registers. Settings in the nRF52840's flash that the chip reads at reset, such as NFCPINS and REGOUT0. |
| VBUS | USB bus voltage. The 5 V supply line from a USB host. The firmware reads the POWER peripheral's VBUS detect bit to tell whether the board has USB power. |
| VDD | The nRF52840's main supply rail. It sets the GPIO high level and the highest voltage an SAADC input may see. Powered through VDDH, the chip sets VDD from UICR REGOUT0. |
| VDDH | The nRF52840's high-voltage supply pin. On the SuperMini it carries the battery voltage, and it follows USB power while USB is connected. The SAADC reads it divided by five through its internal VDDHDIV5 input. |
| 6KRO | 6-Key Rollover. USB HID standard allowing up to 6 simultaneous key presses. |
