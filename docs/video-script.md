---
type: video-script
project: Deadline Witness (QNX Global Hackathon)
status: draft for Alex voice-over
written: 2026-12-14
---
# Deadline Witness: video script + shot list

Target: under 2:45 spoken (limit 3:00). About 320 words. Read at a calm pace.
Every number below comes from committed evidence files (README "Evidence of
QNX use" table). Do not add others.

## Captures (silent)
- **Fallback (ready now):** `demo-recorded-20261214.mp4` (73.1 s). Walks through
  the recorded 2026-12-13 overload run logs; it says "recorded ... not a live
  run" on screen. Segment times: `demo-recorded-20261214.segments.txt`.
- **Live (READY, recorded 2026-12-14 10:26 PT):** `demo-live-20261214.mp4`
  (48.0 s, 1920x1080) from `tools/demo-live-vm.sh` on a fresh clone of main
  (24615df) against a freshly booted target. Use it instead of the fallback.
  Live segment times (`demo-live-20261214.segments.txt`):

  | Live seg | Starts | Shows |
  |---|---|---|
  | 1 | 0:00.0 | qemu process + `uname -a` (`QNX qnx-hack 8.0.0 ... x86_64`) |
  | 2 | 0:07.1 | witness start, `/dev/witness`, start receipt (SCHED_FIFO 40) |
  | 3 | 0:11.8 | feed 1500 events + 3 hog bursts at FIFO 30 |
  | 4 | 0:22.5 | 4 miss + 4 stop receipts, counters `events=1500 misses=4 stops=4` |
  | 5 | 0:30.9 | host checker, PASS (miss-to-STOP max 232.1 us) |
  | 6 | 0:34.4 | replay_report.py command |
  | chart | 0:40.0-0:48.0 | replay page still `replay-demo-live-20261214.png` |

  The live run's numbers (1500 events, 4 misses, 232.1 us) are on screen
  only; they are not in the README table. The voice-over keeps the 10k
  numbers below. Live evidence: `demo-live-20261214-evidence/`.
- **Chart still:** `replay-run-20261213-overload-10k.png` (the 10k overload
  run). Use it for shot 6 in both versions.

Stretch or freeze the capture to fit the voice. Do not speed up the voice to fit.

## Shot list and script

| # | Time | Shot (live seg / fallback seg) | Voice-over |
|---|---|---|---|
| 1 | 0:00-0:15 | Title card "Deadline Witness - QNX 8.0", then seg 1 (live: qemu + `uname`; fallback: seg 1-2 `run.txt` top line) | Robots and medical devices rarely fail because a sensor is slow. They fail because nobody noticed it was slow. Deadline Witness is a small QNX 8.0 service that notices, acts, and leaves proof. |
| 2 | 0:15-0:40 | Live seg 1 `uname` line `QNX qnx-hack 8.0.0 ... x86_64` / fallback seg 2 | This is a QNX 8.0 target running in QEMU on x86. I built it with the QNX SDP 8.0 toolchain, qcc. The witness is a QNX resource manager. It creates a device, slash dev slash witness. Every write to it is an event, stamped with a monotonic clock. |
| 3 | 0:40-1:05 | Live seg 2 (witness start, start receipt) / fallback seg 3 (start receipt, `SCHED_FIFO`, `40`) | Every ten milliseconds a timer pulse wakes a deadline thread. That thread runs at SCHED_FIFO priority forty, above the writer. If the newest event is older than fifty milliseconds, it records a miss and sends a STOP pulse to the actuator side. |
| 4 | 1:05-1:35 | Live seg 3-4 (feed + hog, miss/stop lines, counters) / fallback seg 2 hog lines, then seg 4 | Now I try to break it. The feed sends an event every ten milliseconds. Then hog threads at priority thirty spin and starve the writer. Events stop arriving. The deadline thread still runs. It catches each gap and sends STOP. Every decision becomes a receipt. |
| 5 | 1:35-2:05 | Live seg 5 / fallback seg 5-6 (checker PASS, tests OK) | Receipts only matter if you can check them. A Python tool on the host ignores what the target claims. It recomputes which events should have missed from the timestamps alone, then compares. Any mismatch fails the run. It has tests for the ways it used to be fooled. |
| 6 | 2:05-2:30 | Chart still `replay-run-20261213-overload-10k.png` (slow zoom on the table) | In the ten-thousand-event overload run, all ten starved bursts were caught, plus the expected final miss: eleven misses, eleven STOPs. The slowest miss-to-STOP was 118.8 microseconds. With no load, there were zero unexpected misses. |
| 7 | 2:30-2:45 | README "Evidence of QNX use" section, or the repo page | These numbers come from a nested virtual machine, not certified real-time hardware. Next: real camera events and a Raspberry Pi. The code, receipts and build logs are on GitHub. |

## Plain script (for reading)

Robots and medical devices rarely fail because a sensor is slow. They fail
because nobody noticed it was slow. Deadline Witness is a small QNX 8.0 service
that notices, acts, and leaves proof.

This is a QNX 8.0 target running in QEMU on x86. I built it with the QNX SDP
8.0 toolchain, qcc. The witness is a QNX resource manager. It creates a
device, slash dev slash witness. Every write to it is an event, stamped with
a monotonic clock.

Every ten milliseconds a timer pulse wakes a deadline thread. That thread runs
at SCHED_FIFO priority forty, above the writer. If the newest event is older
than fifty milliseconds, it records a miss and sends a STOP pulse to the
actuator side.

Now I try to break it. The feed sends an event every ten milliseconds. Then
hog threads at priority thirty spin and starve the writer. Events stop
arriving. The deadline thread still runs. It catches each gap and sends STOP.
Every decision becomes a receipt.

Receipts only matter if you can check them. A Python tool on the host ignores
what the target claims. It recomputes which events should have missed from
the timestamps alone, then compares. Any mismatch fails the run. It has tests
for the ways it used to be fooled.

In the ten-thousand-event overload run, all ten starved bursts were caught,
plus the expected final miss: eleven misses, eleven STOPs. The slowest
miss-to-STOP was 118.8 microseconds. With no load, there were zero
unexpected misses.

These numbers come from a nested virtual machine, not certified real-time
hardware. Next: real camera events and a Raspberry Pi. The code, receipts and
build logs are on GitHub.

## Source of each number
- 10 ms tick, 50 ms deadline, FIFO 40: `evidence/run-20261213-overload-10k/run.txt`, receipts line 1 (`deadline_prio":40`).
- Hog priority 30, 10 bursts: `run.txt` header `hog_prio=30 bursts=10`.
- 11 misses, 11 STOPs, 118.8 us: `evidence/run-20261213-overload-10k/check.txt`.
- 10 starved bursts + final: `check.txt` miss seqs 182 ... 1833 (10) + 10000.
- Zero unexpected misses at nominal: `evidence/run-20261213-nominal-10k/check.txt` (1 miss = seq 10000, the final event).
