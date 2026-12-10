# Deadline Witness

A QNX 8.0 resource manager that witnesses real-time deadlines. Perception
events are written to `/dev/witness`. A timer pulse checks each event against
its deadline. A missed deadline produces a STOP pulse and a JSON-lines receipt,
and a host-side tool re-checks every timing claim from the receipts.

Entry for the QNX Global Hackathon 2026 (Robotics & Medical).

> Status: work in progress. Step 5 (IPC core) runs on a QNX 8.0 QEMU target.
> Next: a SCHED_FIFO deadline thread, a load and overload run, and replay charts.

## How it works

```
  sensor / client                 /dev/witness (resmgr)                 actuator side
  ---------------                 ---------------------                 -------------
  write("evt 42") ---MsgSend--->  io_write: seq, t_ns, receipt
                                  timer pulse every period:
                                    age(last event) > deadline?
                                      yes -> "miss" receipt
                                             MsgSendPulse(STOP) ---->   on_stop: "stop" receipt
  cat /dev/witness <--MsgReply--  io_read: counters
```

QNX features used: `resmgr_attach` path space, `MsgSend`/`MsgReply` through
the POSIX `write()`/`read()` calls, `timer_create` with `SIGEV_PULSE`,
`pulse_attach`, `MsgSendPulse` on a side-channel connection, and
`CLOCK_MONOTONIC` timestamps.

## Build

Needs QNX SDP 8.0 (the free non-commercial licence from QNX Everywhere).

```bash
source ~/qnx800/qnxsdp-env.sh
make                          # x86_64, for the QEMU target
make TARGET=gcc_ntoaarch64le  # ARM64
```

## Run

On the target (as root, because attaching to `/dev` needs the path-space ability):

```sh
/tmp/witness -p 10 -d 50 -o /tmp/witness.jsonl &   # 10 ms tick, 50 ms deadline
/tmp/feed -n 100 -i 20 -g 50 -G 200                # 100 events, one 200 ms gap
cat /dev/witness
```

From the build host, `scripts/run-on-target.sh` builds, copies, runs the demo
and collects the receipts into `evidence/run-*/`.

## Check the receipts

```bash
python3 tools/check_receipts.py evidence/run-20261210-115559/receipts.jsonl
```

The checker recomputes which events should have missed their deadline from the
event timestamps alone. It then compares that with the misses and STOP pulses
the target recorded, and reports the tick period, detection lag and STOP latency.

## Evidence

| Run | Target | Result |
|---|---|---|
| `evidence/run-20261210-115559` | QNX 8.0.0 x86_64, QEMU/KVM (nested in a Proxmox VM) | 101 events, 3 misses (all expected), 3 STOP pulses; tick period 9.998 to 10.003 ms; miss-to-STOP max 240 us; checker PASS |

These numbers come from a virtual machine on a virtual machine. They show
the logic is correct; they are not hard real-time measurements.

## Licence

Apache-2.0. QNX SDP files are not included; you need your own SDP 8.0 install.
