# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression tests for Member 1's offline report: hash-chain checks,
algorithm A/B support, XSS escaping and the rendered section headings."""

import hashlib
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "report"))
from report import build_report, render_html, verify_chain  # noqa: E402


def make_events(algo: str = "A") -> list[dict]:
    """Build a two-entry chain whose links use the selected algorithm."""
    previous = "0" * 64
    events = []
    for seq, detail in enumerate(("opened", "sealed"), start=1):
        event = {
            "seq": seq,
            "prev_hash": previous,
            "ts": "2026-12-16T12:00:00Z",
            "actor": "Examiner",
            "event": "NOTE",
            "subject": "EV-1",
            "detail": detail,
        }
        payload = "|".join(
            event[key]
            for key in ("prev_hash", "ts", "actor", "event", "subject", "detail")
        )
        raw = payload.encode("utf-8")
        if algo == "B":
            digest = hashlib.blake2b(raw, digest_size=32).hexdigest()
        else:
            digest = hashlib.sha256(raw).hexdigest()
        event["hash"] = digest
        previous = digest
        events.append(event)
    return events


def sample_report(events: list[dict], algo: str = "A") -> dict:
    return {
        "tool": "ALETHEIA OS",
        "generated_at": "2026-12-16T12:00:00Z",
        "case": {
            "case_id": "CASE-1",
            "examiner": "<script>alert(1)</script>",
            "root": "/cases/CASE-1",
            "chain_algo": algo,
        },
        "evidence": [],
        "custody": events,
        "timeline": list(reversed(events)),
        "checkpoints": [],
        "protection": [],
        "last_checkpoint": None,
        "chain": verify_chain(events, algo),
        "summary": {
            "evidence_count": 0,
            "verified": 0,
            "mismatched": 0,
            "chain_valid": True,
            "chain_entries": len(events),
            "checkpoint_count": 0,
        },
    }


class ReportTests(unittest.TestCase):
    def test_valid_chain_sha256(self):
        events = make_events("A")
        result = verify_chain(events, "A")
        self.assertTrue(result["valid"])
        self.assertEqual(result["entries"], 2)
        self.assertEqual(result["algo"], "A")
        self.assertEqual(result["tail"], events[-1]["hash"])

    def test_valid_chain_blake2b(self):
        events = make_events("B")
        result = verify_chain(events, "B")
        self.assertTrue(result["valid"], result)
        self.assertEqual(result["entries"], 2)
        self.assertEqual(result["algo"], "B")
        self.assertEqual(result["tail"], events[-1]["hash"])

    def test_chain_with_wrong_algorithm_is_rejected(self):
        events = make_events("B")
        result = verify_chain(events, "A")
        self.assertFalse(result["valid"])
        self.assertEqual(result["broken_seq"], 1)

    def test_changed_detail_breaks_chain(self):
        for algo in ("A", "B"):
            with self.subTest(algo=algo):
                events = make_events(algo)
                events[0]["detail"] = "altered"
                result = verify_chain(events, algo)
                self.assertFalse(result["valid"])
                self.assertEqual(result["broken_seq"], 1)

    def test_missing_link_breaks_chain(self):
        events = make_events("A")
        result = verify_chain(events[1:], "A")
        self.assertFalse(result["valid"])
        self.assertEqual(result["broken_seq"], 2)

    def test_report_escapes_user_supplied_text(self):
        events = make_events("A")
        output = render_html(sample_report(events))
        self.assertIn("&lt;script&gt;alert(1)&lt;/script&gt;", output)
        self.assertNotIn("<script>", output)
        self.assertIn("Custody chain: VALID", output)
        self.assertIn("Event timeline", output)
        self.assertIn("Evidence protection state", output)

    def test_report_shows_broken_chain_and_algorithm(self):
        events = make_events("B")
        events[0]["detail"] = "altered"
        data = sample_report(events, "B")
        self.assertFalse(data["chain"]["valid"])
        output = render_html(data)
        self.assertIn("BROKEN at seq 1", output)
        self.assertIn("chain algorithm B", output)
        self.assertIn("BLAKE2b", output)

    def test_build_report_reads_case_database(self):
        # build_report() should fail clearly on a directory without case.db.
        with self.assertRaises(SystemExit):
            build_report("/nonexistent/aletheia-case")


if __name__ == "__main__":
    unittest.main()
