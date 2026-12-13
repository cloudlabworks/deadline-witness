#!/usr/bin/env python3
"""Host-side check of /dev/witness receipts (JSON lines).

Re-derives the deadline decisions from the event timestamps and compares them
with what the witness recorded on the target. Exits non-zero on any mismatch.

    python3 tools/check_receipts.py evidence/run-*/receipts.jsonl

Copyright 2026 Alex Alvord
SPDX-License-Identifier: Apache-2.0
"""
import json
import statistics
import sys


def main(path: str) -> int:
    with open(path, encoding="utf-8") as source:
        recs = [json.loads(line) for line in source if line.strip()]
    start = next((r for r in recs if r["kind"] == "start"), None)
    if start is None:
        print("FAIL: no start receipt")
        return 1
    deadline = start["deadline_ns"]
    period = start["period_ns"]
    events = [r for r in recs if r["kind"] == "event"]
    misses = [r for r in recs if r["kind"] == "miss"]
    stops = [r for r in recs if r["kind"] == "stop"]
    ticks = [r for r in recs if r["kind"] == "tick"]
    problems = []
    if sum(r["kind"] == "start" for r in recs) != 1:
        problems.append("expected exactly one start receipt")
    if not events:
        problems.append("no event receipts")
    if deadline <= 0 or period <= 0:
        problems.append("non-positive deadline or period")
    if any(r["kind"] == "error" for r in recs):
        problems.append("target emitted error receipt")
    event_by_seq = {e["seq"]: e for e in events}

    # 1. Event sequence numbers are 1..N with no gaps, timestamps non-decreasing.
    seqs = [e["seq"] for e in events]
    if seqs != list(range(1, len(events) + 1)):
        problems.append("event seq not contiguous")
    if any(b["t_ns"] < a["t_ns"] for a, b in zip(events, events[1:])):
        problems.append("event timestamps go backwards")

    # 2. Expected misses: an event whose successor arrives later than the
    #    deadline (or never arrives) must produce exactly one miss.
    expected = set()
    for a, b in zip(events, events[1:] + [None]):
        if b is None or b["t_ns"] - a["t_ns"] > deadline:
            expected.add(a["seq"])
    recorded = {m["seq"] for m in misses}
    if len(recorded) != len(misses):
        problems.append("duplicate miss receipts")
    # The witness checks on a timer tick, so a successor arriving within one
    # tick period after the deadline can legitimately beat the check.
    borderline = set()
    for a, b in zip(events, events[1:]):
        gap = b["t_ns"] - a["t_ns"]
        if deadline < gap <= deadline + period:
            borderline.add(a["seq"])
    missing = expected - recorded - borderline
    extra = recorded - expected
    if missing:
        problems.append(f"misses not recorded for seq {sorted(missing)}")
    if extra:
        problems.append(f"misses recorded without a late successor: seq {sorted(extra)}")

    # 3. Each miss: age exceeds the deadline, and detection lag is bounded by one tick.
    for m in misses:
        e = event_by_seq.get(m["seq"])
        if e is None:
            problems.append(f"miss seq {m['seq']} has no event")
        elif m["t_ns"] - e["t_ns"] != m["age_ns"]:
            problems.append(f"miss seq {m['seq']} age differs from event timestamps")
        if m["age_ns"] <= deadline:
            problems.append(f"miss seq {m['seq']} age {m['age_ns']} <= deadline")
        lag = m["age_ns"] - deadline
        if lag > period * 2:
            problems.append(f"miss seq {m['seq']} detected {lag} ns after deadline (> 2 ticks)")

    # 4. Each miss is followed by a STOP pulse for the same seq.
    stop_seqs = [s["seq"] for s in stops]
    if sorted(stop_seqs) != sorted(m["seq"] for m in misses):
        problems.append("STOP pulses do not match misses one to one")
    stop_lat = []
    for m in misses:
        s = next((s for s in stops if s["seq"] == m["seq"]), None)
        if s is not None:
            latency = s["t_ns"] - m["t_ns"]
            if latency < 0:
                problems.append(f"STOP seq {m['seq']} precedes its miss")
            stop_lat.append(latency)

    # 5. Tick period from tick receipts.
    tick_periods = []
    for a, b in zip(ticks, ticks[1:]):
        dn = b["n"] - a["n"]
        if dn > 0:
            tick_periods.append((b["t_ns"] - a["t_ns"]) / dn)

    print(f"receipts={len(recs)} events={len(events)} misses={len(misses)} stops={len(stops)} ticks_logged={len(ticks)}")
    print(f"deadline_ms={deadline / 1e6:g} period_ms={period / 1e6:g}")
    if tick_periods:
        print(f"tick period ms: mean={statistics.mean(tick_periods) / 1e6:.4f} "
              f"min={min(tick_periods) / 1e6:.4f} max={max(tick_periods) / 1e6:.4f}")
    for m in misses:
        print(f"miss seq={m['seq']} age_ms={m['age_ns'] / 1e6:.3f} detect_lag_ms={(m['age_ns'] - deadline) / 1e6:.3f}")
    if stop_lat:
        print(f"miss->STOP latency us: max={max(stop_lat) / 1e3:.1f}")
    if borderline:
        print(f"borderline gaps (within one tick of the deadline): {sorted(borderline)}")
    if problems:
        for p in problems:
            print("FAIL:", p)
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1]))
