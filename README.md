# Deadline Witness

A QNX 8.0 resource manager that witnesses real-time deadlines.

Perception events are written to `/dev/witness`. A deadline thread with
SCHED_FIFO scheduling wakes on a periodic timer pulse. On each wake it checks
the age of the last event against a deadline. A missed deadline produces a
STOP pulse to the actuator side and a JSON-lines receipt. A host-side tool
then replays the receipts and fails the run if any timing claim does not hold.

Entry for the QNX Global Hackathon 2026 (Robotics & Medical).

## What it does

- **Takes events.** Any `write()` to `/dev/witness` is an event. It gets a
  sequence number, a `CLOCK_MONOTONIC` timestamp and a receipt.
- **Enforces a deadline.** The deadline thread (SCHED_FIFO, priority 40 by
  default) wakes every period, for example 10 ms. If the last event is older
  than the deadline (for example 50 ms), it writes a `miss` receipt and sends
  a STOP pulse.
- **Acts on a miss.** The STOP pulse goes to a separate connection, like a
  signal to a motor controller to stop safely. The STOP handler writes a
  `stop` receipt.
- **Proves it.** `tools/check_receipts.py` uses only the event timestamps to
  find which events should have missed. It then compares that with the misses
  and STOPs that the target recorded, and reports the tick period, detection
  lag and miss-to-STOP latency. Any mismatch, error receipt, negative latency
  or empty run is a FAIL.
- **Shows it.** `tools/replay_report.py` makes a self-contained HTML timeline
  from a run. It refuses to render receipts that fail the check.

## Architecture

```
 QNX 8.0 target (QEMU x86_64)
 +-----------------------------------------------------------------------+
 |                                                                       |
 |  feed / sensor client           witness process                       |
 |  ---------------------          ----------------------------------    |
 |  write("evt 42") --MsgSend-->   resmgr dispatch thread                |
 |                                   io_write: seq, t_ns, "event"        |
 |  cat /dev/witness <-MsgReply-     io_read: counters                   |
 |                                          |  PI mutex (shared state)   |
 |  timer_create(SIGEV_PULSE)               v                            |
 |    every period  ----pulse---->  deadline thread (SCHED_FIFO 40)      |
 |                                   age(last event) > deadline?         |
 |                                     yes: "miss" receipt               |
 |                                          MsgSendPulse(STOP) --+       |
 |                                                               |       |
 |                                  STOP handler (pulse_attach) <-+      |
 |                                     "stop" receipt                    |
 |                                                                       |
 |  hog (overload test): N threads, SCHED_FIFO 30, busy-spin             |
 |    starves the writer (default priority), but not the deadline thread |
 +-----------------------------------------------------------------------+
                 | receipts.jsonl (scp)
                 v
 build host: tools/check_receipts.py  -> PASS / FAIL
             tools/replay_report.py   -> replay.html
```

QNX features used: `resmgr_attach` path space, `MsgSend`/`MsgReply` through
POSIX `write()`/`read()`, `timer_create` with `SIGEV_PULSE`,
`MsgReceivePulse` on a private channel, `pulse_attach` and `MsgSendPulse` on a
side-channel connection, a SCHED_FIFO thread, `PTHREAD_PRIO_INHERIT` mutexes,
pulses that carry the deadline thread's priority, and `CLOCK_MONOTONIC`.

## Build

Needs **QNX SDP 8.0** (the free non-commercial licence from QNX Everywhere,
installed with QNX Software Center) on a Linux build host. We used Ubuntu
24.04. No SDP files are in this repo.

```bash
git clone https://github.com/cloudlabworks/deadline-witness.git
cd deadline-witness
source ~/qnx800/qnxsdp-env.sh  # your SDP 8.0 install path
make                           # qcc -Vgcc_ntox86_64: witness, feed, hog
```

`make` runs `qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -std=gnu11` for each file
in `src/`. The output goes to `build/gcc_ntox86_64/`. For ARM64, use
`make TARGET=gcc_ntoaarch64le`.

## Target: QNX 8.0 on QEMU x86_64

The SDP includes `mkqnximage`, which makes a QNX 8.0 QEMU image. We ran it
with KVM on the build host. The target is on the libvirt host-only bridge
`virbr0`.

```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/qnxvm && cd ~/qnxvm
mkqnximage --type=qemu --arch=x86_64 --noprompt --ssh-ident=none \
           --ip=dhcp --hostname=qnx-hack --run=-h
```

The console prints the target IP address. Ours was `192.168.122.5`.

## Run

The scripts build (where needed), copy the binaries to the target over SSH,
run the test, and collect the receipts into `evidence/run-*/`. `TARGET_PW` is
the target's root password (the `mkqnximage` default unless you changed it).
The scripts need `sshpass` on the build host.

```bash
# Short demo: 100 events at 20 ms, then one 200 ms gap
TARGET_IP=192.168.122.5 TARGET_PW=... scripts/run-on-target.sh

# Load runs: 10,000 events at 10 ms
TARGET_PW=... MODE=nominal  N=10000 I=10 scripts/run-load.sh
TARGET_PW=... MODE=overload N=10000 I=10 scripts/run-load.sh   # + 10 hog bursts
```

By hand on the target (as root, because attaching to `/dev` needs the
path-space ability):

```sh
/tmp/witness -p 10 -d 50 -P 40 -o /tmp/witness.jsonl &  # 10 ms tick, 50 ms deadline, FIFO 40
/tmp/feed -n 100 -i 20 -g 50 -G 200                     # 100 events, one 200 ms gap
/tmp/hog -P 30 -c 2 -s 300                              # 2 FIFO-30 threads spin 300 ms
cat /dev/witness                                        # counters
```

## Check the receipts

```bash
python3 tools/check_receipts.py evidence/run-20261213-overload-10k/receipts.jsonl
python3 tools/replay_report.py evidence/run-20261213-overload-10k/receipts.jsonl replay.html
python3 -m unittest discover -s tests -v
```

## Evidence of QNX use

- **Code:** `src/witness.c` contains the resource manager (`resmgr_attach`,
  `io_write`, `io_read`), the timer pulse, the SCHED_FIFO deadline thread, the
  PI mutexes and the STOP pulse path. `src/hog.c` is the SCHED_FIFO load tool.
- **Build and target logs:** `evidence/run-*/build.txt` (the `qcc
  -Vgcc_ntox86_64` command lines), `evidence/run-*/run.txt` (the target
  `uname -a` and console output), and `evidence/run-*/sha256.txt` (the binary
  hashes). The target reports
  `QNX qnx-hack 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`.
- **Receipts:** `evidence/run-*/receipts.jsonl` (raw, from the target) and
  `evidence/run-*/check.txt` (checker output).
- **Clean-checkout rebuild:** `evidence/clean-build-20261214/` (fresh clone of
  24615df, README steps in order: 6/6 tests, 4/4 committed runs PASS, target smoke PASS).

| Run | What | Result (from the evidence files) |
|---|---|---|
| `run-20261210-115559` | IPC core, before the SCHED_FIFO thread: 100 events at 20 ms + 1 shell write, one 200 ms gap | 101 events, 3 misses (all expected), 3 STOP pulses; tick period 9.998 to 10.003 ms; miss-to-STOP max 240 us; checker PASS |
| `run-20261213-fifo-smoke` | Same demo on the SCHED_FIFO deadline thread | 101 events, 3 misses (all expected), 3 STOPs; tick period 9.9986 to 10.0032 ms; miss-to-STOP max 362.0 us; checker PASS |
| `run-20261213-nominal-10k` | 10,000 events at 10 ms, no load | 1 miss (the expected one after the final event), 1 STOP; tick period 9.9966 to 10.0027 ms; miss-to-STOP max 95.8 us; checker PASS |
| `run-20261213-overload-10k` | Same feed + 10 bursts of 2 SCHED_FIFO-30 hog threads x 300 ms, which starve the writer | 11 misses (10 starved bursts + the final event), 11 STOPs; tick period 9.9957 to 10.1225 ms; miss-to-STOP max 118.8 us; checker PASS |

**Limits.** All runs are on a QNX 8.0 QEMU/KVM target in a nested VM (QEMU
inside a Proxmox VM). The numbers show that the logic and the priority design
work. They are not hard real-time measurements. A STOP is a software pulse
that a handler receives, not a physical actuator stop.

## AI disclosure

Built by Alex Alvord with the CloudLab Works lab agent, which drafted code and
tests; Alex directed scope and approves the submission.

## Licence

Apache-2.0. QNX SDP files are not included; you need your own SDP 8.0 install.
