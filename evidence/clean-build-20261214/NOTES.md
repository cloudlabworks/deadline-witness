# Clean-checkout rebuild, 2026-12-14

Run on the Ubuntu 24.04 build host (QNX SDP 8.0) with `clean-build-vm.sh`,
which follows the README steps in order:

1. Boot the target with the README `mkqnximage ... --run=-h` command
   (fresh boot 18:16 UTC; console shows `Startup complete`, target 192.168.122.5).
   `boot.log` stops after the old target was stopped, because `--run=-h` keeps
   QEMU attached to the launching shell; the boot itself completed.
2. Fresh `git clone` of main at commit 24615df.
3. `source ~/qnx800/qnxsdp-env.sh`, `make` (qcc -Vgcc_ntox86_64).
4. `python3 -m unittest discover -s tests -v`: 6/6 OK.
5. `tools/check_receipts.py` on all committed `evidence/run-*/receipts.jsonl`: 4/4 PASS.
6. `scripts/run-on-target.sh` smoke on the QEMU target, then the checker:
   101 events, 3 misses (all expected), 3 STOP pulses, miss-to-STOP max 105.8 us: PASS.

Binary SHA-256 values in `clean-build.log` and `smoke/sha256.txt`.
Home-directory paths in `clean-build.log` are shortened to `~`.
