# Dip recorder

For frame dips that come at random and cannot be repeated: Kyty keeps the last seconds of what its parts did in memory
and writes them to a file only when frames come late. Off by default; for tests, not for everyday play.

1. Start the title with `KYTY_DIP_RECORDER=1` and play. Nothing to press.
2. A frame over 45 ms, or a second over 35.5 ms on average, writes a few MB to
   `~/.local/share/KytyPS5-Native/dips/` (4 s before to 2 s after). At most 150 files a run.
   For a title at 60 fps set `KYTY_DIP_RECORDER_FRAME_MS=25` and `KYTY_DIP_RECORDER_AVG_MS=18`.
3. `dipreport.py FILE...` compares the slow frames with the calm ones of the same file: lock waits, guest waits and who
   ended them, command scans, file reads, new memory blocks, CPU and queue time per thread, GPU clock, free memory.
   `dipreport.py --events -200 50 FILE` lists every event of that stretch.

It says what happened together with a dip; that something is the cause needs a test with it changed. Code: `src/common/dipRecorder.h`.
