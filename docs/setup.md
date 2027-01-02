# Development Environment Setup

Set up the nRF Connect SDK toolchain for building Hallmark firmware on macOS (Apple Silicon).

## Prerequisites

- macOS with Homebrew
- Python 3.10+ (3.14 tested)
- Git, CMake, Ninja
- ~6 GB disk space for the SDK workspace

## 1. Install system dependencies

```sh
brew install dtc
```

## 2. Create Python virtual environment

```sh
mkdir -p ~/.ncs
python3 -m venv ~/.ncs/.venv
source ~/.ncs/.venv/bin/activate
pip install west
```

## 3. Initialize nRF Connect SDK v3.2.1

```sh
cd ~/.ncs
west init -m https://github.com/nrfconnect/sdk-nrf --mr v3.2.1
west update
```

This clones ~51 repositories. Takes 10-20 minutes depending on network speed.

## 4. Install Python dependencies and register Zephyr

```sh
source ~/.ncs/.venv/bin/activate
west zephyr-export
pip install -r ~/.ncs/zephyr/scripts/requirements.txt
pip install -r ~/.ncs/nrf/scripts/requirements.txt
pip install -r ~/.ncs/bootloader/mcuboot/scripts/requirements.txt
```

## 5. Install Zephyr SDK 0.17.4

Download from [Zephyr SDK releases](https://github.com/zephyrproject-rtos/sdk-ng/releases/tag/v0.17.4).

For macOS ARM64:

```sh
cd ~
curl -LO https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v0.17.4/zephyr-sdk-0.17.4_macos-aarch64.tar.xz
tar xf zephyr-sdk-0.17.4_macos-aarch64.tar.xz
mv zephyr-sdk-0.17.4 .zephyr-sdk-0.17.4
cd .zephyr-sdk-0.17.4
./setup.sh
```

Verify the ARM toolchain:

```sh
~/.zephyr-sdk-0.17.4/arm-zephyr-eabi/bin/arm-zephyr-eabi-gcc --version
# arm-zephyr-eabi-gcc (Zephyr SDK 0.17.4) 12.2.0
```

## 6. Build the firmware

From the hallmark repo root:

```sh
source ~/.ncs/.venv/bin/activate
export ZEPHYR_BASE=~/.ncs/zephyr

west build -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd)
```

A successful build produces `build/firmware/zephyr/zephyr.uf2` (~140 KB).

This default build is the central, the half on USB, and it scans real keys. It reads the sensors of the half it runs on through the MUXes and receives the other half over UART0. The other half runs the peripheral build. Build it into a directory of its own:

```sh
west build -d build/firmware-peripheral -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_ROLE_PERIPHERAL=y
```

That build produces `build/firmware-peripheral/firmware/zephyr/zephyr.uf2`. The peripheral scans its own sensors and sends them over UART0. It has no keymap and no USB keyboard.

The two builds above make one keyboard: the central is the left half, and the peripheral is the right half. For a right central, add `-DCONFIG_HALF_RIGHT=y` to the central's build and `-DCONFIG_HALF_LEFT=y` to the peripheral's. A central drops the packets of a peripheral built as its own half, and then reads the other half's keys at rest.

Those builds talk over the cable. To carry the keys over Bluetooth instead, build both halves with `-DCONFIG_LINK_RADIO=y`:

```sh
west build -d build/firmware-radio -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y
west build -d build/firmware-radio-peripheral -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y -DCONFIG_ROLE_PERIPHERAL=y
```

The build warns that `BT_ATT_SENT_CB_AFTER_TX` is experimental. The two halves pair the first time both are on, and remember each other when they are flashed again with a UF2 file. A half that has to pair with a new partner is flashed once with an image built with `-DCONFIG_LINK_RADIO_FORGET=y` as well, and then with its normal image again. Build the image that forgets in a directory of its own. A build directory keeps every option it was once given, so the normal image built there would keep the link off. [The radio link](firmware.md#the-radio-link) says what the pairing protects. Boards have run the link only in the builds of [section 9](#9-test-the-link-on-two-bare-boards-optional), with made-up keys, and no board has run the image that forgets.

On a board with nothing wired to it the sensor inputs float, and what the central's build then sends to the host is not known. For such a board, build the fake scan into a directory of its own:

```sh
west build -d build/firmware-fake -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_FAKE_SCAN=y
```

That build produces `build/firmware-fake/firmware/zephyr/zephyr.uf2`. The fake scan needs no sensor, no MUX, and no second half. It is a build of the central: `CONFIG_FAKE_SCAN` depends on the central role, and a peripheral build drops it with a Kconfig warning. Each option stays set in a build directory once it is passed, which is why each of these builds has its own.

The base variant, `supermini_nrf52840/nrf52840`, has its console on UART0, which the default build and the peripheral build give to the link between the halves, so `link_uart.c` fails those builds. Pass `-DCONFIG_FAKE_SCAN=y` to build the fake scan and keep the UART console. To build the real scan, move the console to RTT and give UART0 the link's pins and its 1 Mbaud rate, which the UF2 variant's overlay holds: `-DCONFIG_UART_CONSOLE=n -DCONFIG_USE_SEGGER_RTT=y -DCONFIG_RTT_CONSOLE=y -DDTC_OVERLAY_FILE=$(pwd)/firmware/boards/supermini_nrf52840_nrf52840_uf2.overlay`. Without the overlay UART0 stays at the console's 115200 baud, and `link_uart.c` fails that build too. The build with all four flags links, and no board has run it. The Bluetooth link does not use UART0, so a build of the base variant with `-DCONFIG_LINK_RADIO=y` keeps the UART console and needs none of this.

To clean and rebuild:

```sh
rm -rf build
west build -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd)
```

## 7. Flash via UF2

1. Connect the SuperMini nRF52840 via USB. If macOS asks whether to allow the accessory, click **Allow**, or no drive mounts. The bootloader and the flashed app are separate USB devices, so it may ask again after flashing.
2. Double-tap RST to enter bootloader mode. If the board has no reset button, RST is the third header pin in the column that starts with B+ (B+, GND, RST, VCC). Short it to the GND pin above it twice within half a second. A USB drive named **NICENANO** appears, and the board enumerates as `nice!nano` (USB `239a:00b3`).
3. Check the bootloader:

   ```sh
   cat /Volumes/NICENANO/INFO_UF2.TXT
   ```

   Its `SoftDevice:` line must name S140 6.1.1, whose bootloader loads the app at 0x26000. Bootloaders up to 0.6.2 print `S140 version 6.1.1`, and 0.6.3 and later print `S140 6.1.1`. A bootloader built with S140 7.x loads it at 0x27000, and this image will not boot there.
4. Copy the UF2 file to the drive. For a board with nothing wired to it, copy the fake scan build:

   ```sh
   cp build/firmware-fake/firmware/zephyr/zephyr.uf2 /Volumes/NICENANO/
   ```

   The default build is `build/firmware/zephyr/zephyr.uf2`. Flash it to the half that connects to the host, and flash `build/firmware-peripheral/firmware/zephyr/zephyr.uf2` to the other half.

   The board resets as soon as it has the whole image, so `cp` can exit with `could not copy extended attributes ... Device not configured` even after a good flash. Check that the board comes back as described below.

After the reset the board enumerates as USB `1209:0001` (`Hallmark Keyboard`, manufacturer `Hallmark`) with three functions: a keyboard, a consumer control that carries the media, brightness, and browser keys, and the serial console. In the fake scan build, a fake scan drives the keyboard. It types `hallmark ` every 5 seconds into whatever window has the keyboard focus, the first time 3 seconds after reset if the host has enumerated the keyboard by then. Open an empty text file before plugging the board in. The blue LED is the charge indicator, and it flickers when no battery is connected.

`1209:0001` is a pid.codes test ID. It is fine on the bench and must be replaced before a board leaves it.

The fake scan presses no consumer key unless the mute check is built in. Two checks cover the consumer control:

- **The host sees it.** This works with any build of the central and changes nothing on the host. A peripheral build has no HID interface. On macOS:

  ```sh
  hidutil list | grep -i hallmark
  ```

  The keyboard is the entry with UsagePage 1 and Usage 6. The consumer control is the entry with UsagePage 12 and Usage 1. `hidutil` prints both columns in decimal.
- **Its keys arrive.** Build the mute check into a directory of its own and flash `build/firmware-mute/firmware/zephyr/zephyr.uf2`:

  ```sh
  west build -d build/firmware-mute -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_FAKE_SCAN=y -DCONFIG_FAKE_SCAN_MUTE_CHECK=y
  ```

  After each `hallmark ` the fake scan taps Mute twice, 0.5 seconds apart, so the sound goes off and comes back on every 5 seconds. If a report is lost while the host is away, the two taps can end up one apart and leave the sound muted. Press Mute once to bring it back. Pass both options. `CONFIG_FAKE_SCAN_MUTE_CHECK` depends on `CONFIG_FAKE_SCAN`. Without `CONFIG_FAKE_SCAN=y` the build prints a Kconfig warning, drops the mute check, and runs the real scan. Each option stays set in a build directory once it is passed, which is why this build has its own.

A board with the peripheral build enumerates as USB `2fe3:0004` (`CDC ACM serial backend`, manufacturer `Zephyr Project`) with one function, the serial console. Those are Zephyr's defaults for a board whose only USB function is its console. The host sees no keyboard on that board.

This behavior is what the code is built to do. A central with the image of [section 9](#9-test-the-link-on-two-bare-boards-optional) enumerated with these three functions and typed `hello`. No board has run the fake scan build or the mute check yet.

Two things make the double-tap harder than it reads:

- Shorting bare pads bounces, and each bounce is another reset. A third reset leaves the bootloader again. If macOS reports that NICENANO was not ejected properly, the double-tap worked and a later contact undid it. Hold one end of the wire on GND, touch RST twice, and lift away.
- A reboot into the bootloader from software, such as the `b` command of the prototype apps, gives USB 3 seconds to enumerate and then starts the app again. On a slow host the drive never appears. Send the command again.

### A new board without the RST tap

The three boards tested shipped with a test app that enumerates as `Feather nRF52840 Express` (USB `239a:8029`). That app reboots into the bootloader when its serial port is opened at 1200 baud and closed:

```sh
~/.ncs/.venv/bin/python -c "import serial,time; s=serial.Serial('/dev/cu.usbmodemXXXX',1200); s.dtr=True; time.sleep(0.5); s.dtr=False; time.sleep(0.2); s.close()"
```

The board comes back as `nice!nano` (USB `239a:00b3`) in serial DFU mode, which has no NICENANO drive. It took one or two tries. Flash over serial DFU with `adafruit-nrfutil`, installed in a virtual environment of its own so the SDK's stays untouched:

```sh
python3 -m venv tmp/nrfutil-venv
tmp/nrfutil-venv/bin/pip install adafruit-nrfutil
tmp/nrfutil-venv/bin/adafruit-nrfutil dfu genpkg --dev-type 0x0052 --application build/firmware-fake/firmware/zephyr/zephyr.hex tmp/firmware-dfu.zip
tmp/nrfutil-venv/bin/adafruit-nrfutil dfu serial --package tmp/firmware-dfu.zip -p /dev/cu.usbmodemXXXX -b 115200 --singlebank
```

Serial DFU mode does not show `INFO_UF2.TXT`. To read it without a tap, flash an app that has the `b` command, such as [prototyping/stage6-llpm](../prototyping/stage6-llpm/), and send `b`.

## 8. Verify serial output (optional)

The firmware logs over USB CDC ACM serial. After flashing and reset:

```sh
# Find the serial device
ls /dev/cu.usbmodem*

# Connect (replace with actual device)
screen /dev/cu.usbmodem14101 115200
```

Expected output of the fake scan build, about 4 seconds after reset. The log thread waits that long on the UF2 variant, so the first lines arrive late but keep the timestamp they were logged at:

```
<inf> hallmark: Hallmark firmware v0.0.1
<inf> hallmark: Board: SuperMini nRF52840
<inf> hallmark: Fake scan: types "hallmark " every 5000 ms
<inf> hid: USB host configured the device
```

Each line starts with the timestamp it was logged at. The first three are logged a few milliseconds after boot. The last is logged when the host configures the board, and again after each bus reset. It also sends the lines before it to a host that took longer than 4 seconds. A build with the mute check logs `types "hallmark " then taps Mute twice` in the third line. The default build logs `Real scan: the left half is the central, the other half is on UART0` there, or `the right half` when built with `-DCONFIG_HALF_RIGHT=y`. Nothing else is logged while the host takes every report and the link is healthy, except perhaps a link count or two as the halves start. A warning that the report queue is full means states queued faster than the host took them. The default build without its other half logs `No packet from the other half in 5000 ms` every 5 s. [What the link logs](firmware.md#what-the-link-logs) lists the lines about the link.

The peripheral build logs the first two lines and then `Real scan: the right half is the peripheral, and sends its keys on UART0`, or `the left half` when built with `-DCONFIG_HALF_LEFT=y`. It logs nothing after that while the link is healthy, with the same exception: the Power Manager holds a peripheral at the 1 ms scan period and takes no battery reading. No board has run the peripheral build with a real scan or on the cable, so this output is not checked.

With `-DCONFIG_LINK_RADIO=y` that line ends in `Bluetooth` instead of `UART0`, on either half. The link then logs each change:

```
<inf> link_radio: Looking for another half to pair with
<inf> link_radio: Paired with the other half
<inf> link_radio: Link up: interval 1000 us, PHY 2M, 35 bytes per packet, security level 2
```

A paired half logs `Looking for the paired half` in the first line and does not pair again. A paired central that does not find its partner logs that line every 3 s. The other halves log it once for each search. When the link is lost, both halves log `Lost the other half` with the reason. A peripheral without USB runs from its battery. It logs `Battery:` with the voltage once a minute, and `Scan period:` when it slows or speeds up. Its console is on USB, so those lines need another console, such as RTT.

Press `Ctrl-A` then `Ctrl-\` to exit screen.

## 9. Test the link on two bare boards (optional)

Two SuperMinis with nothing wired to them can test the link between the halves. `CONFIG_FAKE_HALF=y` makes up the samples of each board's own keys, and the rest is the real firmware. Two boards ran steps 1 to 5 over the radio on 2026-12-29 and the central counted fewer packets than the healthy count below. A later test found packets that failed on the air and were sent again, more of them with the boards further apart ([The radio link](firmware.md#the-radio-link)). Nobody has tried the cable, the battery, or forgetting a partner.

1. Build both halves for the link you test. For the radio:

   ```sh
   west build -d build/link-central -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y -DCONFIG_FAKE_HALF=y
   west build -d build/link-peripheral -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y -DCONFIG_FAKE_HALF=y -DCONFIG_ROLE_PERIPHERAL=y
   ```

   For the cable:

   ```sh
   west build -d build/cable-central -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_FAKE_HALF=y
   west build -d build/cable-peripheral -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_FAKE_HALF=y -DCONFIG_ROLE_PERIPHERAL=y
   ```

   Each image needs a directory of its own. A build directory keeps every option it was once given, even when a later command leaves the option out.

2. Flash the image of the central to one board and the image of the peripheral to the other, as in [section 7](#7-flash-via-uf2). For the radio they are `build/link-central/firmware/zephyr/zephyr.uf2` and `build/link-peripheral/firmware/zephyr/zephyr.uf2`, and for the cable the same files under `build/cable-central` and `build/cable-peripheral`. Disconnect the first board before you connect the second. A board starts as soon as it is flashed, and a central with its peripheral types into whatever window has the focus. For the cable link, join D1 of the peripheral to D0 of the central, and GND to GND.
3. With the peripheral disconnected, connect the central over USB and open its console, as in [section 8](#8-verify-serial-output-optional). With one board connected there is one port to choose. Leave the console open.
4. Open an empty text file, and leave the keyboard focus in it.
5. Connect the peripheral over USB. The central logs that it found the other half, and `hello` arrives in the text file every 5 seconds. Every letter comes from the peripheral:

   ```
   <inf> link_radio: Paired with the other half
   <inf> link_radio: Link up: interval 1000 us, PHY 2M, 35 bytes per packet, security level 2
   <inf> central: Link: 5000 packets in 5000 ms, longest gap 1 ms
   ```

   Over the cable only the last of these lines appears. If one of the others does, both boards have the image for the radio. If the count stays at 0 packets, one of them may have it: the line `Made-up keys:`, which each board logs at its start, ends in `UART0` in an image for the cable and in `Bluetooth` in one for the radio. The peripheral has a console of its own, on a second port.

How to read the count, which the central logs every 5 seconds:

- **About 5000 packets and a gap of 1 or 2 ms** is what a healthy link shows. A few packets more or fewer can be the edge of a report or lost packets, and one report cannot tell which. The first count is lower, because it includes the time before the halves were connected. Over the radio its gap is about 10 ms, because the link starts at a 10 ms interval. Until the first packet arrives, every report says 0 packets and a gap of 0 ms.
- **Clearly fewer packets, report after report,** are lost ones, scans that the peripheral skipped because earlier packets were still on their way, or an interval above 1 ms. Over the radio, two boards lost none, and nearly every skip went with a packet that failed on the air and had to be sent again. So over the radio first move the boards closer together, with the antenna ends in free air. The [radio link test](../prototyping/link-test/) tells the causes apart, and it types nothing. When a link that was up goes down, the next report still counts the packets from before. Each report after that shows 0 packets and a longer gap.
- **A gap above 20 ms** can release every key of the half. The central releases them when it scans more than 20 ms after the last packet. Then a letter that was tapped inside the gap is missing, and a letter that was down before the gap and is still down after it can come twice, because the key goes down again. A finished keyboard does the same. Each tap of this build lasts 40 ms.
- **Over the radio** the count leaves out the packets that the central drops after such a gap. They are 3 when the link comes back at once, and more when it comes back in pieces, more than 12 ms apart. The gap includes that time.

What to try over the radio, and what to look for:

| Try | Look for |
|-----|--------|
| Unplug the peripheral while it types, and plug it in again | The central logs `Lost the other half` about 1 s later. A word that was cut off stays short, and no letter stays held down. After the peripheral starts again, the central logs `Link up` without `Paired`, and `hello` comes again |
| Unplug both, and repeat steps 3 to 5 | The central logs `Looking for the paired half` and `Link up`, without `Paired` |
| Start the peripheral on a battery, with no USB cable in from the start | `hello` comes as before. If it comes only once USB is plugged in, one possible cause is a wait for USB power at the start ([Power Manager: not built or not measured](firmware.md#power-manager-not-built-or-not-measured)) |
| Run the peripheral from a battery, and move it around | How the count and the longest gap change with the place. They need not get worse steadily with distance |
| Make the peripheral forget the central, as below | The central logs `Refused a half that does not hold the key`, again and again. Disconnect the peripheral, from its battery too, make the central forget too, and repeat steps 3 to 5. The central then logs `Paired` |

To make a half forget its partner, flash an image that forgets, let it run for a second, and then flash the image from step 1 again. Build the images while the peripheral is disconnected, from its battery too, or its letters arrive in your terminal. The image forgets at its start. Its own console shows `Pairing forgotten` from about 4 seconds after that. The image that forgets needs a build directory of its own. In the directory of step 1 the option would stay on, and that image would keep the link off. Keep `-DCONFIG_FAKE_HALF=y` here too. Without it the central reads its floating inputs and can type anything:

```sh
west build -d build/link-central-forget -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y -DCONFIG_FAKE_HALF=y -DCONFIG_LINK_RADIO_FORGET=y
west build -d build/link-peripheral-forget -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y -DCONFIG_FAKE_HALF=y -DCONFIG_LINK_RADIO_FORGET=y -DCONFIG_ROLE_PERIPHERAL=y
```

What this build cannot test: the latency of a key, the sensors, and the slower scans of a quiet half, because the peripheral types too often to slow down. It does not read the battery either, so a line `Battery: 0 mV` means nothing.

## Tested versions

| Tool | Version |
|---|---|
| nRF Connect SDK | v3.2.1 |
| Zephyr | 4.2.99 (ncs-v3.2.1) |
| Zephyr SDK | 0.17.4 |
| ARM GCC | 12.2.0 |
| West | 1.5.0 |
| Python | 3.14.3 |
| dtc | 1.7.2 |
| Host | macOS (Apple Silicon) |
| Board | micro-nrf ProMicro nRF52840 (three boards), nice!nano UF2 bootloader 0.6.0, S140 6.1.1 |

CI (`.github/workflows/build-and-test.yml`) builds both board variants and both roles in Nordic's `sdk-nrf-toolchain` container for the same nRF Connect SDK tag and Zephyr SDK, runs the host tests, and checks formatting with clang-format 23.1.5. Bump the workflow's versions, and its pinned Zephyr SDK checksums, when this table changes.

## Board definition

Hallmark builds against its own HWMv2 board definition in `boards/supermini/supermini_nrf52840/`. The `-DBOARD_ROOT=$(pwd)` flag in the build command tells west where to find it.

Zephyr also ships a board for this hardware, [`promicro_nrf52840`](https://docs.zephyrproject.org/latest/boards/others/promicro_nrf52840/doc/index.html), which names the SuperMini in its documentation. The two differ:

- **Link address.** Under the nRF Connect SDK, sysbuild turns on Partition Manager, which ignores the devicetree code partition and links the app at 0x0. Built with NCS v3.2.1, the upstream UF2 variant links at 0x0 too, while the bootloader loads the image at 0x26000. Ours turns Partition Manager off for the UF2 variant in `Kconfig.sysbuild`, and its `CMakeLists.txt` fails the build if Partition Manager comes back on.
- **Peripherals.** Upstream enables UART0, I2C0, I2C1, SPI2, and PWM0, and turns the NFC pins (P0.09, P0.10) into GPIOs. Ours enables UART0 in the base variant only and does not set `nfct-pins-as-gpios`. The nice!nano bootloader may already have cleared UICR.NFCPINS, which makes P0.09 and P0.10 plain GPIO; see the Stage 5 pin audit in [prototyping/README.md](../prototyping/README.md).
- **Power.** Ours selects DC/DC mode for REG1 and describes the VCC LDO enable on P0.13.

The board is pin-compatible with Nice!Nano v2. Key differences:
- LED colors are swapped (red = user LED on P0.15, blue = charger)
- P0.13 controls the VCC LDO (active high)
- Uses the Adafruit nRF52 Bootloader with UF2 flashing (flash offset 0x26000)
- Some batches lack the 32.768 kHz crystal. The board selects the crystal as its 32 kHz clock source and waits for it at boot, so for those batches add `-DCONFIG_CLOCK_CONTROL_NRF_K32SRC_RC=y` to the build command. The three boards tested have the crystal.
