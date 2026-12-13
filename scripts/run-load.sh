#!/usr/bin/env bash
# Load runs for step 6, on the build host. MODE=nominal: N events at I ms, no
# CPU load. MODE=overload: the same feed, plus K bursts of FIFO hog threads at
# HOG_PRIO (above the writer, below the deadline thread) every 2 s.
#   TARGET_PW=... MODE=nominal|overload N=10000 I=10 scripts/run-load.sh
set -euo pipefail
TARGET_IP="${TARGET_IP:-192.168.122.5}"; TARGET_PW="${TARGET_PW:?set TARGET_PW}"
MODE="${MODE:-nominal}"; N="${N:-10000}"; I="${I:-10}"
HOG_PRIO="${HOG_PRIO:-30}"; BURSTS="${BURSTS:-10}"; BURST_MS="${BURST_MS:-300}"
OUT="${OUT:-evidence/run-$(date +%Y%m%d-%H%M%S)-$MODE}"
SSH_OPTS=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5)
cd "$(cd "$(dirname "$0")/.." && pwd)"; mkdir -p "$OUT"
t() { SSHPASS="$TARGET_PW" sshpass -e ssh "${SSH_OPTS[@]}" "root@$TARGET_IP" "$@"; }
sha256sum build/gcc_ntox86_64/* > "$OUT/sha256.txt"
SSHPASS="$TARGET_PW" sshpass -e scp "${SSH_OPTS[@]}" build/gcc_ntox86_64/witness build/gcc_ntox86_64/feed build/gcc_ntox86_64/hog "root@$TARGET_IP:/tmp/"
{
  echo "## mode=$MODE n=$N interval_ms=$I hog_prio=$HOG_PRIO bursts=$BURSTS burst_ms=$BURST_MS"
  t 'uname -a'
  t 'slay -f witness 2>/dev/null; rm -f /tmp/witness.jsonl; /tmp/witness -p 10 -d 50 -P 40 -o /tmp/witness.jsonl >/tmp/witness.log 2>&1 & sleep 1'
  if [ "$MODE" = overload ]; then
    t "/tmp/feed -n $N -i $I & sleep 2; i=0; while [ \$i -lt $BURSTS ]; do /tmp/hog -P $HOG_PRIO -c 2 -s $BURST_MS; sleep 2; i=\$((i+1)); done; wait"
  else
    t "/tmp/feed -n $N -i $I"
  fi
  t 'sleep 1; cat /dev/witness; slay -f witness; true'
} 2>&1 | tee "$OUT/run.txt"
SSHPASS="$TARGET_PW" sshpass -e scp "${SSH_OPTS[@]}" "root@$TARGET_IP:/tmp/witness.jsonl" "$OUT/receipts.jsonl"
python3 tools/check_receipts.py "$OUT/receipts.jsonl" | tee "$OUT/check.txt"
