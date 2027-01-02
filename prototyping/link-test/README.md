# Radio link test

Finds out what becomes of the scans that never reach the central over the radio link, on two SuperMinis with nothing wired to them. It is the keyboard firmware with its own link, built with `CONFIG_LINK_TEST=y`. The packets carry numbers in place of key depths, so the boards type nothing.

The test answers two questions ([#165](https://github.com/flwrenn/hallmark/issues/165)):

- Is a missing scan lost on the air, or did the peripheral never send it?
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
3. It runs for 10 minutes and shows the time left. `--minutes` changes that.
4. It saves the log and the report in [results/](results/).

Two low sounds and a sentence mean that it needs you. One clear sound means that a step worked. Three clear sounds mean that the test is over.

Connect one board at a time. A board can still hold an image that types, and two of those type as soon as both have power. A board with the test image does not connect to one without it.

`link_test.py run --no-flash` repeats the test on boards that have the images. `link_test.py report <log>` prints the report of a saved log again.

The two boards must be each other's partner, or have none. If the script says that they do not hear each other and both have power, make both forget their partner as in [docs/setup.md, section 9](../../docs/setup.md#9-test-the-link-on-two-bare-boards-optional), and run the script again.

## How it tells them apart

The peripheral numbers every scan, and every packet that it hands to the radio. The central counts the packets that arrive, and its controller reports each connection event. One event carries one packet, and there is one event per scan.

| Column | What it counts | What a high number means |
|---|---|---|
| Scans never sent | Scans that Flow replaced with a newer one | The peripheral could not send in time. The next two columns say why |
| Packets lost after sending | Packets that the radio took and that never arrived | The radio gave up on a packet. It repeats one until it is acknowledged, so this should be 0 |
| Events that failed on the air | Connection events in which the packet of one board did not reach the other intact. Either direction costs the event | Interference, distance, or the way the boards lie |
| Events with nothing new in them | Connection events that worked both ways and brought no new packet | The limit in flight: the peripheral had a scan and was not allowed to send it yet |
| Age of a scan at arrival | How long a scan took to reach the central | Packets wait behind others |
| Age of the newest scan at the central | How old the newest scan that the central has is, averaged over all the time | Missing scans and late ones both raise it |

The clocks of the two boards are not set to each other. The two ages are therefore only given as differences between settings.

The peripheral changes the setting every 2 seconds, in blocks of four windows with every setting once. A room that gets worse from one minute to the next does so for all four alike, and the report compares the settings only within a block. The order changes from block to block, so that no setting always follows the same one. The first 0.2 s of a window is not counted. Each block also starts its scans 61 us later against the connection events, because whether a scan catches the next event depends on that distance.

The script also notes in which windows the mouse moved, because a wireless mouse uses the same frequencies. It reads no position.

## The rule for the limit

Written down before the first run on boards:

- The better limit is the one that gives the central a younger newest scan. That is the last column of the second table, and the interval has to leave out 0.
- When the interval holds 0, the limit stays at 2.
- The share of scans that arrive is reported with it and does not decide. 3 in flight can deliver more scans and still deliver older ones.

## What it cannot show

- **The latency of a key.** The ages have no zero.
- **The link of a keyboard in a case, or at a distance.** It shows the place where the boards lie.
- **Why Stage 6 measured more on another day.** The setting with 3 in flight and 20 bytes is close to the Stage 6 app in what it sends. If that setting falls short too, the reason is not in the limit or the packet size. That app also let more than 3 packets wait, because it counted a packet only until the controller had it.
- **Gaps that end in the first 0.2 s of a window.** They are not counted.
