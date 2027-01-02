# Stage 4 replay tool

A host script and a small C program that grade the Stage 4 rows in [prototyping/README.md](../README.md#stage-4-rapid-trigger--home-row-mods) from Stage 1 and Stage 2 recordings. The firmware's own calibration, rapid trigger, and home row mod code replays each recording on the computer. Nothing here needs a board.

```sh
python3 prototyping/stage4-replay/stage4.py taps --counts-per-mm 147 --count 50 tmp/stage4/taps/*.csv
```

It needs Python 3.10 or later and a C compiler, which `CC` names if it is not `cc`. Each run compiles [replay.c](replay.c) with the modules in `firmware/src/`, so a run always scores the firmware in your working tree.

## Record and grade

A recording alone does not say what the finger did, and a false trigger only counts against that. So each recording holds one kind of press, and you count the presses. In steps 2 to 4, keep your hands off for the first second, press only what the step says, and take your hands off before the end. Delete a recording in which you lost count or mistyped.

1. Measure counts/mm. Run `stage1.py curve`, which has you hold the key down until the capture ends, and divide the usable ADC range by the switch's 3.4 mm of travel. Pass the result as `--counts-per-mm` in every step below.
2. Record taps. Run `stage1.py taps --out tmp/stage4/taps` 22 times and tap 50 times in each, as fast as you type. A pass needs 1000 taps that the firmware saw, so two recordings are spare. Let the key come all the way up between taps.

   ```sh
   python3 prototyping/stage4-replay/stage4.py taps --counts-per-mm N --count 50 tmp/stage4/taps/*.csv
   ```

3. Record letters. Wire the six Stage 2 keys as T, H, E, C, A, and S on channels 0 to 5, placed where your fingers reach them on the Colemak-DH layout. Run `stage2.py record --settle S --out tmp/stage4/letters` 10 times. In each, type "the cat sat" 10 times without the spaces, at your normal speed, and hold nothing as a modifier. Each sentence ends and starts with T, so pause between sentences until T is all the way up.

   ```sh
   python3 prototyping/stage4-replay/stage4.py typing --counts-per-mm N --keys thecas --times 10 tmp/stage4/letters/*.csv
   ```

4. Record modifiers. Run `stage2.py record --settle S --out tmp/stage4/modifiers` twice. In each, hold T, E, A, and S 10 times each, as hard as you hold a modifier for a shortcut, and for half a second. The tool replays each key alone, so a hold shorter than its hold time counts as a letter.

   ```sh
   python3 prototyping/stage4-replay/stage4.py holds --counts-per-mm N --keys thecas --count 10 tmp/stage4/modifiers/*.csv
   ```

With one key, `stage1.py repeat` records 20 holds. Grade them with `holds --keys t --count 20`.

| Option | Meaning |
|---|---|
| `--keys` | The letter on each channel, from channel 0. A `.` leaves a channel out. The letter picks the key's thresholds from `keymap_hrm_table`. A letter off the home row, such as H or C, has none and is not graded |
| `--channel` | `taps` on a Stage 2 recording: the channel you tapped. Default 0 |
| `--text` | `typing`: what you typed each time. Default "the cat sat" |
| `--try t=1.4/180` | `typing` and `holds`: score T with a hold depth of 1.4 mm and a hold time of 180 ms instead of the firmware's values. Repeat it for each key. With one key, the depth decides only how far the finger may ease before the hold is decided: up to the actuation point once the key is past the depth, and less than the rapid trigger sensitivity before that. Use it for [#32](https://github.com/flwrenn/hallmark/issues/32) and [#33](https://github.com/flwrenn/hallmark/issues/33) |

`typing` and `holds` also print each key's shallowest and deepest stroke. A finger's hold depth has to be shallower than its shallowest hold. If it is also deeper than the finger's deepest letter, no letter becomes a modifier when another key is tapped inside it.

## How it grades

The script finds your strokes in the raw readings, without the firmware's events. A stroke starts within 0.3 mm of rest, goes deeper, and comes back. A dip inside it is a wobble, however large. The readings must hold exactly as many strokes as you counted, and the smallest must be more than twice as large as any other movement. Otherwise the rows read `inconclusive`. Record again then. Do not change `--count` to match the warning, because your count is the only evidence that is not in the readings.

When the key does not come back to rest between two taps, that partial release looks the same as a wobble inside one tap. If all movements larger than the noise add up to your count, the script still prints the missed actuations, which shows what a coarse sensitivity costs in fast partial taps. It grades nothing from that recording.

Each firmware event then belongs to the stroke it falls in, so a false trigger and a missed tap do not cancel out.

| Row | Measured | Enough for a pass |
|---|---|---|
| RT false triggers | Presses after the first in a stroke, at 0.1, 0.2, and 0.5 mm | 1000 taps the firmware saw |
| RT min sensitivity | The finest setting with no false trigger, among those three and the calculated 3 x sigma. Never finer than the calculated one. Sigma is the median over the recordings' first seconds | 1000 taps the firmware saw |
| HRM false activations | Times a modifier went down in a `typing` recording because a key was down for its hold time. One keystroke can do it twice. The row is never graded, because a second key can add and remove modifiers and the replay does not see it | Never |
| HRM key held alone | Whether every hold became a modifier without typing its letter first. A letter typed after the modifier is not counted. It also prints the slowest one, from the first press, which is the key's hold time | 20 holds |

A row with too few strokes reads `inconclusive`, unless the errors already seen would cross the fail line over 100 taps. In the held alone row, one missed hold is a `FAIL` at any count. Rows that the plan sets no limit for show `-`:

- **RT missed actuations.** Strokes with no press. It says how many never reached the actuation point, which the first press from rest needs at any sensitivity.
- **Time-only 150 ms.** The baseline for [#35](https://github.com/flwrenn/hallmark/issues/35), scored on the same recordings.
- **HRM modifier up before the finger lifts.** The longest time a held modifier was up before the key first came up to half its deepest point. A held modifier goes up at the actuation point, 1.0 mm in the firmware now, once it has also come up by the rapid trigger sensitivity. So a finger that relaxes that far lets go of it. An undecided key short of its hold depth can go up before that point, at a rapid trigger reversal. It then types its letter.

Every graded row reads `inconclusive` when any recording on the command line has a problem, and a `WARNING` line names the file and the reason. The reasons are:

- a late or dropped sample
- no late and dropped counts in the `#` line, which means that an older `stage1.py` or `stage2.py` wrote it
- a key that moved in the hands-off second
- a key that is still down at the end
- strokes that do not match your count, or that do not come back to rest

## Choices

- **A command-line C program, compiled on each run.** A shared library would need the firmware's structs described again in Python. A CMake target could go stale. The compile takes a fraction of a second.
- **The modules, not `pipeline.c`.** The pipeline fixes its thresholds at compile time, so it cannot run at three sensitivities. `replay.c` calls the same modules in the same order, for one key.
- **Depths scale with counts/mm.** The firmware's depths are counts that assume 147 counts/mm, but their comments give mm. The replay keeps the mm and converts them at your measured ratio. At 147 it uses the firmware's exact counts. Calibration's settings come from `he_scan_default_config` and do not scale, because they follow noise and not travel.
- **`hrm_config` and `rt_config` express the time-only baseline.** A depth threshold no reading can reach leaves the 150 ms alone to decide. #35 compares against the usual home row mod on a plain switch, so the baseline also puts the rapid trigger sensitivity out of reach. Its key goes down at the actuation point and up at the release point.
- **Home row keystrokes only.** H and C cannot misfire. Counting them would make the false activation rate look lower.

## Limits

- **Six keys are not prose.** "the cat sat" has exactly six letters, so the Stage 2 keys can type the plan's sentence without its spaces. Of its nine letters, seven land on T, E, A, and S, so 100 sentences give 700 home row keystrokes. They come from the left index finger, both middle fingers, and the left pinky. No ring finger types. The 100 sentences of mixed prose in [#34](https://github.com/flwrenn/hallmark/issues/34) need a full board. So do R, N, I, and O, reaches to the other rows, the thumb on the space bar, and shortcuts mixed into text.
- **A pass is not proof of the rate.** With no error in n strokes, the true rate is below about 3/n at 95% confidence, if the strokes are independent. 700 clean keystrokes support 1/233 and not 1/500. 1000 clean taps support 1/333.
- **Each key replays alone.** In the firmware, a key that the other hand taps makes a deep home row key a modifier, and a letter of the same hand makes it a letter. The replay shows neither. So `typing` misses the false activations of a roll whose second key comes up first, and counts a long letter that a letter of the same hand would have settled in time, and `holds` shows how long a key held alone takes, not how late a shortcut is. Both need a replay of all six channels through the keymap, which the tool does not have. The keymap also forces an undecided key to a tap when `KEYMAP_QUEUE_LEN` events wait behind it, and the replay does not.
- **One counts/mm for every key, and a straight line.** The magnet's field does not change evenly with travel, so 0.2 mm near rest and 0.2 mm near bottom-out are different counts. The firmware makes the same assumption.
- **Two slips can cancel out.** The script misses a tap that is smaller than the noise, or one before which the key did not come back to rest. If you also press once without counting it, the count still matches, and the script takes the wrong press as the tap.
- **A wobble is a false trigger.** If your finger really moves 0.15 mm during one tap, a 0.1 mm sensitivity presses twice. The row counts that against the sensitivity, because you meant one tap.

## Tests

```sh
python3 -m unittest discover -s prototyping/stage4-replay
```

CTest runs the same tests as `stage4_replay`. They score made-up recordings with known answers, which shows that the tool works and says nothing about Stage 4.
