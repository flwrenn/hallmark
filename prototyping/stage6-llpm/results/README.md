# Stage 6 run output

What `stage6.py measure` produced for the Stage 6 result in [prototyping/README.md](../../README.md#stage-6-llpm-wireless-parallel).

| File | Content |
|---|---|
| `windows-2026-11-28.csv` | One row per stream window from 2026-11-28 and 2026-11-29: placement label, requested interval, transmit power, channels left out, and the window's counts |
| `transcript-windows-2026-11-28.txt` | The printed output those rows come from |
| `extract_windows.py` | Rebuilds the CSV from the transcript |
| `p8-3m-los-*.json`, `p8-5m-los-*.json` | Full `measure` output for the 3 m and 5 m line-of-sight runs at +8 dBm |

The JSON files of every run before the second 3 m set were deleted with the working copy they sat in, under an ignored `tmp/`, and the first 3 m set stopped before it wrote one. Their printed output survived in the session transcript. A script copied it here, dropping the lines before the first measurement line of each command and shortening home directories, and changing nothing else. One block is the exception: the check typed by hand after the 3 m timeout is kept whole, command included, under a three-line note written by hand. The transcript has one line per window, so those runs lack the events per channel and the single ping times. Some commands piped the output through `grep`, so a few blocks also lack the per-channel misses, and the spacing of the first misses survives for 10 windows.

A row whose `notes` column is empty ran to its end. The four `5m-obstructed` rows read `ended early`. Five `bench` rows with no packets come from an instrument fault that was fixed the same night, in which only the first window after a connection worked. The two JSON files were written before `measure` gained its `runs_requested` key, so they lack it. The first 3 m run's pass with 27 channels left out produced no window and so has no row: the script got no reply within 60 s. The transcript keeps that timeout and the check made by hand right after it.

Labels: `bench` and `desk` are both boards on USB about 20 cm apart, `1m` is flat against the power bank and laptop, `1m-clear` and later have the antenna ends in free air, `los` is line of sight, and `p8` is +8 dBm. `final-check` was taken at 2 m and the `review-check` runs at the desk, all at +8 dBm.
