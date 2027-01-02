# Stage 4 replay tool

A host script and a small C program that grade the Stage 4 rows in [prototyping/README.md](../README.md#stage-4-rapid-trigger--home-row-mods) from Stage 1 and Stage 2 recordings. All keys of a recording go together through the firmware's own calibration and pipeline, on the computer. Nothing here needs a board.

**No real typing has been graded.** No Stage 1 or Stage 2 recording exists yet, so no Stage 4 row has a result.

```sh
python3 prototyping/stage4-replay/stage4.py taps --counts-per-mm 147 --count 50 tmp/stage4/taps/*.csv
```

It needs Python 3.10 or later and a C compiler, which `CC` names if it is not `cc`. Each run compiles [replay.c](replay.c) with the modules in `firmware/src/`, so a run always scores the firmware in your working tree.

## Record and grade

A recording alone does not say what the finger did, and a false trigger only counts against that. So each recording holds one kind of press, and you count the presses. In steps 2 to 5, keep your hands off for the first second, press only what the step says, and take your hands off before the end. Delete a recording in which you lost count or mistyped. Steps 3 to 5 use the same wiring.

1. Measure counts/mm. Run `stage1.py curve`, which has you hold the key down until the capture ends, and divide the usable ADC range by the switch's 3.4 mm of travel. Pass the result as `--counts-per-mm` in every step below.
2. Record taps. Run `stage1.py taps --out tmp/stage4/taps` 22 times and tap 50 times in each, as fast as you type. A pass needs 1000 taps that the firmware saw, so two recordings are spare. Let the key come all the way up between taps.

   ```sh
   python3 prototyping/stage4-replay/stage4.py taps --counts-per-mm N --count 50 tmp/stage4/taps/*.csv
   ```

3. Record letters. Wire the six Stage 2 keys as T, H, E, C, A, and S on channels 0 to 5, placed where your fingers reach them on the Colemak-DH layout. Run `stage2.py record --settle S --out tmp/stage4/letters` 10 times. In each, type "the cat sat" 10 times without the spaces, at your normal speed, and hold nothing as a modifier. Each sentence ends and starts with T, so pause between sentences until T is all the way up.

   ```sh
   python3 prototyping/stage4-replay/stage4.py typing --counts-per-mm N --times 10 tmp/stage4/letters/*.csv
   ```

4. Record modifiers held alone. Run `stage2.py record --settle S --out tmp/stage4/modifiers` twice. In each, hold T, E, A, and S 10 times each, one key at a time, as hard as you hold a modifier for a shortcut, and for half a second. A hold shorter than its hold time is a letter.

   ```sh
   python3 prototyping/stage4-replay/stage4.py holds --counts-per-mm N --count 10 tmp/stage4/modifiers/*.csv
   ```

5. Record shortcuts. Run `stage2.py record --settle S --out tmp/stage4/shortcuts` twice. In each, hold T and tap H, then hold S and tap H, then hold A and tap H, then hold E and tap C. Repeat these four, in that order, until you have made each one 10 times. Make them as you do at work, and let both keys come all the way up after each one.

   ```sh
   python3 prototyping/stage4-replay/stage4.py shortcuts --counts-per-mm N --times 10 tmp/stage4/shortcuts/*.csv
   ```

With one key, `stage1.py repeat` records 20 holds. Grade them with `holds --keys t --count 20`.

| Option | Meaning |
|---|---|
| `--keys` | `typing`, `holds`, and `shortcuts`: the key on each channel, from channel 0. Default `thecas`, the wiring of step 3. A letter is the key that types it on the base layer, `_` is Space, and `.` leaves a channel out. The key's place on the layout gives its hand and its thresholds. In `typing` and `holds`, a key off the home row, such as H or C, can decide other keys and is not graded itself. In `shortcuts` it is a key you tap, so how it goes down counts |
| `--channel` | `taps` on a Stage 2 recording: the channel you tapped. Default 0 |
| `--text` | `typing`: what you typed each time. Default "the cat sat". Its spaces count only when `--keys` has `_` |
| `--pairs` | `shortcuts`: what you made each time, in order, as the key held and the key tapped. Default "th sh ah ec". Add `tc` to see a shortcut on one hand |
| `--try t=1.4/180` | `typing`, `holds`, and `shortcuts`: score T with a hold depth of 1.4 mm and a hold time of 180 ms instead of the firmware's values. Repeat it for each key. For a key held alone, the depth decides only how far the finger may ease before the hold is decided: up to the actuation point once the key is past the depth, and less than the rapid trigger sensitivity before that. Use it for [#32](https://github.com/flwrenn/hallmark/issues/32) and [#33](https://github.com/flwrenn/hallmark/issues/33) |

`typing`, `holds`, and `shortcuts` also print the shallowest and deepest stroke of each home row key you pressed. A key held alone becomes its modifier at any depth past the actuation point, once it has been down for its hold time. For a key tapped by the other hand to decide it sooner, the finger's hold depth has to be shallower than its shallowest hold. If that depth is also deeper than the finger's deepest letter, no letter becomes a modifier when another key is tapped inside it.

## How it grades

The script finds your strokes in the raw readings, without the firmware's events. A stroke starts within 0.3 mm of rest, goes deeper, and comes back. A dip inside it is a wobble, however large. The readings must hold exactly as many strokes as you counted, and the smallest must be more than twice as large as any other movement. Otherwise the rows read `inconclusive`. Record again then. Do not change `--count` to match the warning, because your count is the only evidence that is not in the readings.

When the key does not come back to rest between two taps, that partial release looks the same as a wobble inside one tap. If all movements larger than the noise add up to your count, the script still prints the missed actuations, which shows what a coarse sensitivity costs in fast partial taps. It grades nothing from that recording.

Each press that the firmware saw then belongs to the stroke it falls in, so a false trigger and a missed tap do not cancel out. A press can reach the host much later, when another key has decided it. For the keys that `--keys` can name, the keymap makes one report for each press and each release, in the order the keys went down and up. So the tool knows which press a late report belongs to.

| Row | Measured | Enough for a pass |
|---|---|---|
| RT false triggers | Presses after the first in a stroke, at 0.1, 0.2, and 0.5 mm | 1000 taps the firmware saw |
| RT min sensitivity | The finest setting with no false trigger, among those three and the calculated 3 x sigma. Never finer than the calculated one. Sigma is the median over the recordings' first seconds | 1000 taps the firmware saw |
| HRM false activations | Presses in a `typing` recording that reached the host as a modifier, because of time or of a key tapped by the other hand or a thumb. One keystroke can do it twice | 500 home row keystrokes |
| HRM key held alone | Whether every hold became a modifier without typing its letter first. A letter typed after the modifier is not counted. It also prints the slowest one, from the first press, which is the key's hold time | 20 holds |

A row with too few strokes reads `inconclusive`, unless the errors already seen would cross the fail line over 100 taps or 50 keystrokes. In the held alone row, one missed hold is a `FAIL` at any count. Rows that the plan sets no limit for show `-`:

- **RT missed actuations.** Strokes with no press. It says how many never reached the actuation point, which the first press from rest needs at any sensitivity.
- **Time-only 150 ms.** The baseline for [#35](https://github.com/flwrenn/hallmark/issues/35), scored on the same recordings.
- **HRM shortcuts.** How many came out right, and how late their keys were. In a right one the host received the tapped key once, while the modifier key held its modifier and no other modifier was down, and the modifier key typed no letter. The time runs from the press of the tapped key, at the actuation point, to the report that carries it. The scan, the link, and USB come on top of it.
- **HRM modifier up before the finger lifts.** The longest time a held modifier was up before the key first came up to half its deepest point. A held modifier goes up at the actuation point, 1.0 mm in the firmware now, once it has also come up by the rapid trigger sensitivity. So a finger that relaxes that far lets go of it. An undecided key short of its hold depth can go up before that point, at a rapid trigger reversal, while no other key waits ahead of it. It then types its letter.

Every graded row reads `inconclusive` when any recording on the command line has a problem, and a `WARNING` line names the file and the reason. The reasons are:

- a late or dropped sample
- no late and dropped counts in the `#` line, which means that an older `stage1.py` or `stage2.py` wrote it
- a key that moved in the hands-off second
- a key that is still down at the end
- strokes that do not match your count, or that do not come back to rest
- a press of a key that you declared no stroke for
- a press that had not reached the host when the recording ended
- two keys down at once in a `holds` recording, because neither was held alone
- a shortcut whose two keys were never down together

## Choices

- **A command-line C program, compiled on each run.** A shared library would need the firmware's structs described again in Python. A CMake target could go stale. The compile takes a fraction of a second.
- **`pipeline_scan_depth()` decides everything.** `replay.c` calibrates each reading as HE Scan does and gives the pipeline the depths. Keys that are not recorded stay at rest. To try other thresholds, it replaces the ones in the pipeline's state. `keymap_set_hrm()` takes the hold thresholds. At 147 counts/mm and with no `--try`, all of them are the firmware's own. A test presses six keys at random and compares every report with [reference.c](reference.c), which takes the firmware's own path through HE Scan, Merge, and the pipeline.
- **You name the key on each channel.** Nothing else in the repository settles it. Stage 2 numbers its channels and not its keys, and `he_scan_key_map` is a placeholder for the PCB. So `--keys` is an input, and its default is the wiring of step 3.
- **Depths scale with counts/mm.** The firmware's depths are counts that assume 147 counts/mm, but their comments give mm. The replay keeps the mm and converts them at your measured ratio. At 147 it uses the firmware's exact counts. Calibration's settings come from `he_scan_default_config` and do not scale, because they follow noise and not travel.
- **The time-only baseline runs in the same pipeline.** Another key must not decide there. So its hold depth is one that no reading reaches, and its keys sit on the six thumb positions, which belong to neither hand. One exception stays, as in the firmware: once `KEYMAP_QUEUE_LEN` events wait, the next one makes the oldest undecided key a letter. That takes eight events of other keys within its 150 ms, where a tap is two events, a press and a release. [#35](https://github.com/flwrenn/hallmark/issues/35) compares against the usual home row mod on a plain switch, so the baseline also puts the rapid trigger sensitivity out of reach. Its key goes down at the actuation point and up at the release point.
- **Home row keystrokes only.** H and C cannot misfire. Counting them would make the false activation rate look lower.

## Limits

- **Six keys are not prose.** "the cat sat" has exactly six letters, so the Stage 2 keys can type the plan's sentence without its spaces. Of its nine letters, seven land on T, E, A, and S, so 100 sentences give 700 home row keystrokes. They come from the left index finger, both middle fingers, and the left pinky. No ring finger types. The 100 sentences of mixed prose in [#34](https://github.com/flwrenn/hallmark/issues/34) need a full board. So do R, N, I, and O, reaches to the other rows, and shortcuts mixed into text. Space can take the place of one of the six keys, and a thumb decides a home row key as the other hand does.
- **A pass is not proof of the rate.** With no error in n strokes, the true rate is below about 3/n at 95% confidence, if the strokes are independent. 700 clean keystrokes support 1/233 and not 1/500. 1000 clean taps support 1/333.
- **One board, and no link.** In the keyboard, the keys of one half cross a cable or the radio. A packet can arrive late, and a silence of more than 20 ms releases that half's keys. The replay has every key in every scan.
- **One counts/mm for every key, and a straight line.** The magnet's field does not change evenly with travel, so 0.2 mm near rest and 0.2 mm near bottom-out are different counts. The firmware makes the same assumption.
- **Two slips can cancel out.** The script misses a tap that is smaller than the noise, or one before which the key did not come back to rest. If you also press once without counting it, the count still matches, and the script takes the wrong press as the tap.
- **A wobble is a false trigger.** If your finger really moves 0.15 mm during one tap, a 0.1 mm sensitivity presses twice. The row counts that against the sensitivity, because you meant one tap.

## Tests

```sh
python3 -m unittest discover -s prototyping/stage4-replay
```

CTest runs the same tests as `stage4_replay`. They score made-up recordings with known answers, which shows that the tool works and says nothing about how anyone types.
