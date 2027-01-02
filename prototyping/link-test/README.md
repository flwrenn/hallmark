# Radio link test

Finds out what becomes of the scans that never reach the central over the radio link, on two SuperMinis with nothing wired to them. It is the keyboard firmware with its own link, built with `CONFIG_LINK_TEST=y`. The packets carry numbers in place of key depths, so the boards type nothing.

The test answers two questions ([#165](https://github.com/flwrenn/hallmark/issues/165)):

- Why is a scan missing: was its packet lost, did the limit hold it back, or did the peripheral skip it because the radio had to repeat another one?
- Does the link do better with 3 packets in flight than with 2, or with 20 bytes of payload than with 28?

## Run it

Set up the toolchain as in [docs/setup.md](../../docs/setup.md). From the repository root, build both images:

```sh
west build -d build/link-test-central -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y -DCONFIG_FAKE_HALF=y -DCONFIG_LINK_TEST=y
west build -d build/link-test-peripheral -b supermini_nrf52840/nrf52840/uf2 firmware/ -- -DBOARD_ROOT=$(pwd) -DCONFIG_LINK_RADIO=y -DCONFIG_FAKE_HALF=y -DCONFIG_LINK_TEST=y -DCONFIG_ROLE_PERIPHERAL=y
```

Disconnect both boards, and start the script:

```sh
~/.ncs/.venv/bin/python prototyping/link-test/link_test.py run
```

The script does the rest and says aloud what it needs:

1. It asks for the first board and a double-tap on its RST pad, and makes it the peripheral. Leave it connected.
2. It asks for the second board the same way, and makes it the central.
3. It runs until it has 10 minutes of whole blocks, and shows the time left. `--minutes` changes that. When it cannot use what it measures, it says why, and after three minutes without a whole block it stops and says that it failed.
4. It saves the log and the report in [results/](results/).

Two low sounds and a sentence mean that it needs you. One clear sound means that a step worked. Three clear sounds mean that the test is over.

Connect one board at a time. A board can still hold an image that types, and two of those type as soon as both have power. A board with the test image sends and takes no keys, so nothing is typed once one of the two has it.

`link_test.py run --no-flash` repeats the test on boards that have the images. `link_test.py report <log>` prints the report of a saved log again.

The two boards must be each other's partner, or have none. If the script says that they do not hear each other and both have power, make both forget their partner as in [docs/setup.md, section 9](../../docs/setup.md#9-test-the-link-on-two-bare-boards-optional), and run the script again.

## How it tells them apart

The peripheral numbers every scan, and every packet that it hands to the radio. The central counts the packets that arrive, and its controller reports each connection event. One event carries one packet, and there is one event per scan.

| Column | What it counts | What a high number means |
|---|---|---|
| Scans never sent | Scans that Flow replaced with a newer one | The peripheral could not send in time. The columns about events say why |
| Packets the stack refused | Packets that Bluetooth did not take from the peripheral | The stack had no room, or the connection was going down. This should be 0 |
| Packets lost after sending | Packets that the radio took and that never arrived | The radio gave up on a packet. It repeats one until it is acknowledged, so this should be 0 |
| Events that failed on the air | Connection events in which the packet of one board did not reach the other intact. The radio sends it again, and that takes the event of a later scan. Either direction costs one | Interference, distance, or the way the boards lie |
| Events with nothing new in them | Connection events that worked both ways and brought no new packet | The peripheral had nothing new in the radio. If 2 in flight has these and 3 has none, the limit is the reason |
| Events without a report | Connection events of which the controller told nothing | Up to this many of the events in the column before were failures on the air. A window with more than 0.5% of them is left out |
| Age of a scan at arrival | How long a scan took to reach the central | Packets wait behind others |
| Age of the newest scan at the central | How old the newest scan that the central has is, averaged over all the time | Missing scans and late ones both raise it |

The clocks of the two boards are not set to each other. The two ages are therefore only given as differences between settings.

The tables use whole blocks only. The peripheral changes the setting every 2 seconds, in blocks of four windows with every setting once. A room that gets worse from one minute to the next does so for all four alike, and the report compares the settings only within a block. The first 0.2 s of a window is not counted. The order changes from block to block, and so does the distance between the scans and the connection events, because whether a scan catches the next event depends on it. Both are shuffled, so that the drift between the crystals of the two boards cannot keep step with them.

## The rule for the limit

Written down before the first run on boards:

- The better limit is the one that gives the central a younger newest scan at 28 bytes, the payload of the keyboard. That is the last column in the first row of the second table.
- The difference counts when its whole interval is beyond 0.1 ms. Otherwise the limit stays at 2.
- The share of scans that arrive is reported with it and does not decide. 3 in flight can deliver more scans and still deliver older ones.

The 0.1 ms are there because the distance between scans and events alone can look like a difference. In 1055 simulated sessions in which both limits sent the same, it came to as much as 0.11 ms, and this rule never took it for one. In 600 with a true difference of 0.25 ms it found 597. That simulation knows only when scans and events happen, and no losses.

## Results

2027-01-02, two bare SuperMinis on the two USB ports of a Mac at +8 dBm. [docs/firmware.md](../../docs/firmware.md#the-radio-link) says what the results mean for the link.

| Log | Placement | Blocks | Scans that arrived | Failed on the air | Newest scan with 3 in flight, against 2 |
|---|---|---|---|---|---|
| [161556](results/2027-01-02-161556.md) | About 20 cm apart, antenna ends in free air | 75 | 99.81% | 0.20% | 0.91 ms older (0.86 to 0.96) |
| [162948](results/2027-01-02-162948.md) | Further apart, as on 2026-12-29 | 22 | 98.90% | 1.10% | 1.04 ms older (1.01 to 1.09) |
| [163444](results/2027-01-02-163444.md) | As at first | 22 | 99.79% | 0.22% | 0.92 ms older (0.84 to 0.98) |

By the rule the limit stays at 2. The distances are estimates. The `MOUSE` lines in these logs come from a check of the mouse that was never seen to work and is no longer in the script. The report ignores them. It also leaves out the first windows of each log, which the board had kept from before the console was opened.

## What it cannot show

- **The latency of a key.** The ages have no zero.
- **The link of a keyboard in a case, or at a distance.** It shows the place where the boards lie.
- **Why Stage 6 measured more on another day.** The setting with 3 in flight and 20 bytes is close to the Stage 6 app in what it sends. If that setting falls short too, the limit and the packet size do not explain the whole difference. That app also let more than 3 packets wait, because it counted a packet only until the controller had it.
- **Gaps that end in the first 0.2 s of a window.** They are not counted.
- **Less than one event per window.** The report of an event can come before its packet or after it, so a count of events can be off by one in a window of 1800. That is 0.06 points.
