import contextlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("checker", ROOT / "tools/check_receipts.py")
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)

class ReceiptCheckerTests(unittest.TestCase):
    def fixture(self):
        return [json.loads(s) for s in (ROOT / "evidence/run-20261210-115559/receipts.jsonl").read_text().splitlines()]

    def check(self, records):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "receipts.jsonl"
            path.write_text("".join(json.dumps(r) + "\n" for r in records))
            with contextlib.redirect_stdout(io.StringIO()):
                return checker.main(str(path))

    def test_real_run_passes(self):
        self.assertEqual(self.check(self.fixture()), 0)

    def test_error_receipt_fails(self):
        r = self.fixture(); r.append({"kind":"error", "what":"MsgSendPulse", "errno":1})
        self.assertEqual(self.check(r), 1)

    def test_negative_stop_latency_fails(self):
        r = self.fixture(); m = next(x for x in r if x["kind"] == "miss")
        next(x for x in r if x["kind"] == "stop")["t_ns"] = m["t_ns"] - 1
        self.assertEqual(self.check(r), 1)

    def test_forged_age_fails(self):
        r = self.fixture(); next(x for x in r if x["kind"] == "miss")["age_ns"] += 1
        self.assertEqual(self.check(r), 1)

    def test_empty_events_fail(self):
        self.assertEqual(self.check([self.fixture()[0]]), 1)

    def test_duplicate_start_fails(self):
        r = self.fixture(); r.append(r[0].copy())
        self.assertEqual(self.check(r), 1)

if __name__ == "__main__":
    unittest.main()
