#!/usr/bin/env python3
"""Render a receipt-validated, self-contained HTML replay. No network dependencies."""
import contextlib
import html
import io
import json
from pathlib import Path
import sys
from check_receipts import main as check

def render(source, output):
    capture = io.StringIO()
    with contextlib.redirect_stdout(capture):
        status = check(str(source))
    if status:
        raise ValueError("Refusing report for invalid receipts: " + capture.getvalue())
    rows = [json.loads(s) for s in Path(source).read_text().splitlines() if s.strip()]
    start = next(r for r in rows if r["kind"] == "start")
    events = [r for r in rows if r["kind"] == "event"]
    misses = [r for r in rows if r["kind"] == "miss"]
    stops = [r for r in rows if r["kind"] == "stop"]
    t0 = start["t_ns"]
    end = max(r.get("t_ns", t0) for r in rows)
    def x(t):
        return 40 + 920 * (t-t0) / max(1, end-t0)
    marks = []
    for group, y, color in [(events,55,"#5fb4ff"),(misses,105,"#ffb65f"),(stops,155,"#ff6b77")]:
        for r in group:
            label = html.escape(f"{r['kind']} seq {r['seq']} at {(r['t_ns']-t0)/1e6:.3f} ms")
            marks.append(f'<circle cx="{x(r["t_ns"]):.2f}" cy="{y}" r="4" fill="{color}"><title>{label}</title></circle>')
    table = []
    for m in misses:
        stop = next(s for s in stops if s["seq"] == m["seq"])
        table.append(f"<tr><td>{m['seq']}</td><td>{m['age_ns']/1e6:.3f}</td><td>{(m['age_ns']-start['deadline_ns'])/1e6:.3f}</td><td>{(stop['t_ns']-m['t_ns'])/1e3:.1f}</td></tr>")
    page = f"""<!doctype html><meta charset="utf-8"><title>Deadline Witness receipt replay</title>
<style>body{{font:17px system-ui;background:#101820;color:#eaf0f5;max-width:1050px;margin:40px auto;padding:20px}}td,th{{padding:10px;text-align:left}}pre{{white-space:pre-wrap}}svg{{width:100%;background:#182530}}small{{color:#b5c2ce}}</style>
<h1>Deadline Witness: receipt replay</h1>
<p>{len(events)} events · {len(misses)} deadline misses · {len(stops)} STOP receipts · checker PASS</p>
<p><strong>Replay of recorded target receipts.</strong> QNX 8.0 in nested QEMU/KVM. No hard real-time guarantee; STOP is a received software pulse, not a physical actuator stop.</p>
<p>Timeline, left to right: blue events, amber misses, red STOP receipts. Hover a marker for sequence and elapsed time.</p>
<svg viewBox="0 0 1000 200" role="img" aria-label="Event, miss and STOP receipt timeline">{''.join(marks)}</svg>
<table><tr><th>Event sequence</th><th>Age at detection (ms)</th><th>Detection lag (ms)</th><th>Miss to STOP (µs)</th></tr>{''.join(table)}</table>
<h2>Independent receipt check</h2><pre>{html.escape(capture.getvalue())}</pre>
<small>Source: {html.escape(str(source))}. Deadline policy: {html.escape(str(start.get('deadline_policy','not recorded')))} priority {html.escape(str(start.get('deadline_prio','not recorded')))}.</small>"""
    Path(output).write_text(page)
    return len(events), len(misses), len(stops)

if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: replay_report.py receipts.jsonl output.html")
    print("Rendered events/misses/stops:", render(sys.argv[1], sys.argv[2]))
