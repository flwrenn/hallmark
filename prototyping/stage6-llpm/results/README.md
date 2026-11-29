# Stage 6 run output

What `stage6.py measure` produced for the Stage 6 result in [prototyping/README.md](../../README.md#stage-6-llpm-wireless-parallel).

| File | Content |
|---|---|
| `windows-2026-11-28.csv` | One row per stream window from 2026-11-28 and 2026-11-29: placement label, requested interval, transmit power, channels left out, and the window's counts |
| `transcript-windows-2026-11-28.txt` | The printed output those rows come from |
| `extract_windows.py` | Rebuilds the CSV from the transcript |
| `p8-3m-los-*.json`, `p8-5m-los-*.json` | Full `measure` output for the 3 m and 5 m line-of-sight runs at +8 dBm |

The JSON files of the runs before 3 m were deleted with the working copy they sat in, under an ignored `tmp/`. Their printed output survived in the session transcript, and a script copied it here unedited. The transcript has one line per window, so those runs lack the events per channel and the single ping times. Some commands piped the output through `grep`, so a few blocks also lack the per-channel misses.

Labels: `bench` and `desk` are both boards on USB about 20 cm apart, `1m` is flat against the power bank and laptop, `1m-clear` and later have the antenna ends in free air, `los` is line of sight, and `p8` is +8 dBm. `final-check` was taken at 2 m and the `review-check` runs at the desk, all at +8 dBm.
