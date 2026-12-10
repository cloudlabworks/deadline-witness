#!/usr/bin/env bash
# Build on the QNX host, copy to the QEMU target, run the step-5 IPC demo and
# collect the receipts. Runs on the build host (Ubuntu + QNX SDP 8.0).
#
#   TARGET_IP=192.168.122.5 TARGET_PW=... scripts/run-on-target.sh
#
# TARGET_PW is the target's root password (the mkqnximage lab default unless
# you changed it). The target sits on a host-only libvirt bridge.
set -euo pipefail

TARGET_IP="${TARGET_IP:-192.168.122.5}"
TARGET_PW="${TARGET_PW:?set TARGET_PW}"
OUT="${OUT:-evidence/run-$(date +%Y%m%d-%H%M%S)}"
SSH_OPTS=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5)

here="$(cd "$(dirname "$0")/.." && pwd)"
cd "$here"
mkdir -p "$OUT"

# shellcheck disable=SC1091
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh" >/dev/null
make clean >/dev/null
make 2>&1 | tee "$OUT/build.txt"
sha256sum build/gcc_ntox86_64/* | tee "$OUT/sha256.txt"

t() { SSHPASS="$TARGET_PW" sshpass -e ssh "${SSH_OPTS[@]}" "root@$TARGET_IP" "$@"; }
SSHPASS="$TARGET_PW" sshpass -e scp "${SSH_OPTS[@]}" build/gcc_ntox86_64/witness build/gcc_ntox86_64/feed "root@$TARGET_IP:/tmp/"

{
  echo "## target"
  t 'uname -a'
  echo "## start witness (period 10 ms, deadline 50 ms)"
  t 'slay -f witness 2>/dev/null; rm -f /tmp/witness.jsonl; /tmp/witness -p 10 -d 50 -o /tmp/witness.jsonl >/tmp/witness.log 2>&1 & sleep 1; ls -l /dev/witness'
  echo "## shell write"
  t 'echo hello-from-shell > /dev/witness'
  echo "## feed: 100 on-time events at 20 ms, then one 200 ms gap after event 50"
  t '/tmp/feed -n 100 -i 20 -g 50 -G 200'
  t 'sleep 1'
  echo "## counters (cat /dev/witness)"
  t 'cat /dev/witness'
  echo "## stop witness"
  t 'slay -f witness; sleep 1; ls /dev/witness 2>&1 || true'
} 2>&1 | tee "$OUT/run.txt"

t 'cat /tmp/witness.jsonl' > "$OUT/receipts.jsonl"
echo "receipts: $(wc -l < "$OUT/receipts.jsonl") lines -> $OUT/receipts.jsonl"
