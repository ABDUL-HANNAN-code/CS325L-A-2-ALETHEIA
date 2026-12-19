#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""ALETHEIA OS report generator: offline HTML and JSON case reports.

Member 1 (Abdul Sami Umer, 242757) owns the report and dashboard view.
The report shows the case overview, verification match/mismatch with both
digests, the event timeline, protection state and checkpoint result, and the
chain of custody. Reports are generated from the case database only.
"""

from __future__ import annotations

import argparse
import hashlib
import html
import json
import os
import sqlite3
import sys
from datetime import datetime, timezone


def _connect(case_dir: str) -> sqlite3.Connection:
    db = os.path.join(case_dir, "case.db")
    if not os.path.isfile(db):
        raise SystemExit(f"not a case directory (missing case.db): {case_dir}")
    conn = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
    conn.row_factory = sqlite3.Row
    return conn


def _rows(conn: sqlite3.Connection, sql: str, args=()) -> list[dict]:
    return [dict(r) for r in conn.execute(sql, args).fetchall()]


def _digest(algo: str, payload: bytes) -> str:
    if (algo or "A").upper().startswith("B"):
        return hashlib.blake2b(payload, digest_size=32).hexdigest()
    return hashlib.sha256(payload).hexdigest()


def verify_chain(events: list[dict], algo: str = "A") -> dict:
    """Recompute the hash-linked custody journal.

    Algorithm A links entries with SHA-256, algorithm B with BLAKE2b-256.
    The chain hash covers prev_hash, ts, actor, event, subject and detail,
    exactly like db_chain_hash() in the C services.
    """
    prev = "0" * 64
    processed = 0
    for ev in events:
        processed += 1
        stored_prev = str(ev.get("prev_hash", "") or "")
        payload = "|".join(
            str(ev.get(k, "") or "")
            for k in ("prev_hash", "ts", "actor", "event", "subject", "detail")
        )
        expected = _digest(algo, payload.encode("utf-8"))
        if stored_prev != prev:
            return {
                "valid": False,
                "entries": processed,
                "algo": algo,
                "broken_seq": ev.get("seq"),
                "expected": prev,
                "found": str(ev.get("hash", "") or ""),
            }
        if str(ev.get("hash", "") or "") != expected:
            return {
                "valid": False,
                "entries": processed,
                "algo": algo,
                "broken_seq": ev.get("seq"),
                "expected": expected,
                "found": str(ev.get("hash", "") or ""),
            }
        prev = expected
    return {"valid": True, "entries": processed, "algo": algo, "tail": prev}


def build_report(case_dir: str) -> dict:
    case_dir = os.path.realpath(case_dir)
    conn = _connect(case_dir)
    try:
        cases = _rows(conn, "SELECT * FROM cases")
        if not cases:
            raise SystemExit("case database is empty")
        case = cases[0]
        case_id = case["case_id"]
        evidence = _rows(
            conn,
            "SELECT * FROM evidence WHERE case_id=? ORDER BY id",
            (case_id,),
        )
        custody = _rows(
            conn,
            "SELECT * FROM custody WHERE case_id=? ORDER BY seq",
            (case_id,),
        )
        checkpoints = _rows(
            conn,
            "SELECT * FROM checkpoints WHERE case_id=? ORDER BY id",
            (case_id,),
        )
        protection = _rows(conn, "SELECT * FROM protection ORDER BY device")
    finally:
        conn.close()

    algo = (case.get("chain_algo") or "A").upper()[:1]
    if algo not in ("A", "B"):
        algo = "A"
    chain = verify_chain(custody, algo)
    last_checkpoint = checkpoints[-1] if checkpoints else None

    return {
        "tool": "ALETHEIA OS",
        "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "case": case,
        "evidence": evidence,
        "custody": custody,
        "checkpoints": checkpoints,
        "protection": protection,
        "chain": chain,
        "last_checkpoint": last_checkpoint,
        "timeline": list(reversed(custody)),
        "summary": {
            "evidence_count": len(evidence),
            "complete": sum(1 for e in evidence if e["status"] == "complete"),
            "verified": sum(1 for e in evidence if e["status"] == "verified"),
            "mismatched": sum(1 for e in evidence if e["status"] == "mismatch"),
            "partial": sum(1 for e in evidence if e["status"] == "partial"),
            "failed": sum(1 for e in evidence if e["status"] == "failed"),
            "chain_valid": chain["valid"],
            "chain_entries": chain["entries"],
            "checkpoint_count": len(checkpoints),
        },
    }


def _e(value) -> str:
    return html.escape("" if value is None else str(value))


def _pill(status: str) -> str:
    status = _e(status)
    return f"<span class='pill {status}'>{status}</span>"


def render_html(data: dict) -> str:
    case = data["case"]
    chain = data["chain"]
    summary = data.get("summary", {})
    chain_class = "ok" if chain["valid"] else "bad"
    if chain["valid"]:
        chain_text = "VALID"
        chain_line = (
            f"Verified hash chain ({_e(chain.get('algo', 'A'))}): "
            f"{_e(chain.get('entries', 0))} entries, tail "
            f"<code>{_e(str(chain.get('tail', ''))[:24])}…</code>"
        )
    else:
        chain_text = f"BROKEN at seq {_e(chain.get('broken_seq'))}"
        chain_line = (
            f"Chain broken at entry {_e(chain.get('broken_seq'))}. "
            f"Expected <code>{_e(str(chain.get('expected', ''))[:24])}…</code> "
            f"but found <code>{_e(str(chain.get('found', ''))[:24])}…</code>"
        )

    ev_rows = []
    for ev in data.get("evidence", []):
        match = ""
        if ev.get("verified_sha256"):
            same = ev["verified_sha256"] == ev["sha256"]
            match = "MATCH" if same else "MISMATCH"
        ident = ev.get("source_identity", "") or ""
        ev_rows.append(
            "<tr>"
            f"<td><code>{_e(ev['id'])}</code><br><small>{_e(ev.get('label', ''))}</small></td>"
            f"<td>{int(ev.get('size') or 0):,} B<br><small>acquired {_e(ev.get('acquired_at', ''))}</small></td>"
            f"<td>{_pill(ev['status'])}"
            + (f"<br><span class='pill {'complete' if match == 'MATCH' else 'mismatch'}'>{match}</span>" if match else "")
            + "</td>"
            f"<td class='mono'><small>acquired</small><br>{_e(ev.get('sha256', ''))}"
            f"<br><small>verified</small><br>{_e(ev.get('verified_sha256', '') or '—')}"
            f"<br><small>BLAKE2b</small><br>{_e(ev.get('blake2b', '') or '—')}</td>"
            f"<td class='mono'>{_e(ev.get('dest', ''))}</td>"
            f"<td class='mono'><small>source</small><br>{_e(ev.get('source', ''))}"
            f"<br><small>identity</small><br>{_e(ident)}"
            f"<br><small>protection</small><br>{_e(ev.get('protection', '') or '—')}</td>"
            "</tr>"
        )

    timeline_rows = []
    for ev in data.get("timeline", data.get("custody", [])):
        event = str(ev.get("event", ""))
        bad = any(tag in event for tag in ("MISMATCH", "FAILED", "BROKEN"))
        warn = "PARTIAL" in event
        cls = "bad" if bad else ("warn" if warn else "")
        timeline_rows.append(
            f"<li class='{cls}'><span class='tl-ts'>{_e(ev.get('ts', ''))}</span> "
            f"<strong>{_e(event)}</strong> · {_e(ev.get('subject', ''))} "
            f"<small>({_e(ev.get('actor', ''))})</small>"
            f"<div class='tl-detail'>{_e(ev.get('detail', ''))}</div></li>"
        )

    custody_rows = []
    for ev in data.get("custody", []):
        event = str(ev.get("event", ""))
        bad = any(tag in event for tag in ("MISMATCH", "FAILED", "BROKEN"))
        custody_rows.append(
            "<tr>"
            f"<td>{_e(ev.get('seq'))}</td>"
            f"<td>{_e(ev.get('ts'))}</td>"
            f"<td>{_e(ev.get('actor'))}</td>"
            f"<td>{_pill(event.lower()) if bad else _e(event)}</td>"
            f"<td>{_e(ev.get('subject'))}</td>"
            f"<td>{_e(ev.get('detail'))}</td>"
            f"<td class='mono'>{_e(str(ev.get('hash', ''))[:16])}…</td>"
            "</tr>"
        )

    cp_rows = []
    for cp in data.get("checkpoints", []):
        result = str(cp.get("result", ""))
        cp_rows.append(
            "<tr>"
            f"<td>{_e(cp.get('id'))}</td>"
            f"<td>{_e(cp.get('ts'))}</td>"
            f"<td>{_e(cp.get('entries'))}</td>"
            f"<td>{_pill(result)}</td>"
            f"<td class='mono'>{_e(str(cp.get('chain_hash', ''))[:24])}…</td>"
            "</tr>"
        )

    prot_rows = []
    for p in data.get("protection", []):
        state = str(p.get("state", ""))
        prot_rows.append(
            "<tr>"
            f"<td><code>{_e(p.get('device'))}</code></td>"
            f"<td>{_pill(state)}</td>"
            f"<td>{_e(p.get('updated_at'))}</td>"
            "</tr>"
        )

    last_cp = data.get("last_checkpoint")
    if last_cp:
        cp_text = f"last checkpoint {_e(last_cp.get('ts'))} · {_e(last_cp.get('result'))} · {_e(last_cp.get('entries'))} entries"
    else:
        cp_text = "no checkpoint recorded"

    return f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ALETHEIA OS report — {_e(case['case_id'])}</title>
<style>
  :root {{ --ink:#132238; --muted:#5b6b80; --line:#dbe3ec; --teal:#0f766e; --bad:#b42318; --ok:#067647; --warn:#b54708; }}
  * {{ box-sizing:border-box; }}
  body {{ margin:0; font:14px/1.55 -apple-system,"Segoe UI",Roboto,Arial,sans-serif; color:var(--ink); background:#f4f7fa; }}
  .wrap {{ max-width:1140px; margin:0 auto; padding:32px 24px 64px; }}
  header {{ display:flex; justify-content:space-between; align-items:flex-end; border-bottom:3px solid var(--ink); padding-bottom:16px; }}
  h1 {{ margin:0; font-size:24px; letter-spacing:.12em; }}
  h1 span {{ color:var(--teal); }}
  .sub {{ color:var(--muted); font-size:12px; }}
  h2 {{ font-size:14px; text-transform:uppercase; letter-spacing:.08em; margin:32px 0 10px; }}
  .grid {{ display:grid; grid-template-columns:repeat(4,1fr); gap:12px; margin-top:24px; }}
  .card {{ background:#fff; border:1px solid var(--line); border-radius:8px; padding:14px 16px; }}
  .card .k {{ color:var(--muted); font-size:11px; text-transform:uppercase; letter-spacing:.06em; }}
  .card .v {{ font-size:20px; font-weight:600; margin-top:4px; }}
  .pill {{ display:inline-block; padding:1px 8px; border-radius:999px; font-size:11px; font-weight:600; text-transform:uppercase; background:#eef3f8; color:#334155; }}
  .pill.complete,.pill.verified,.pill.valid,.pill.ok,.pill.protected,.pill.verified-match {{ background:#e7f6ee; color:var(--ok); }}
  .pill.partial,.pill.pending,.pill.running,.pill.unprotected {{ background:#fff4e5; color:var(--warn); }}
  .pill.mismatch,.pill.failed,.pill.broken,.pill.error,.pill.bad,.pill.verified-mismatch {{ background:#fdecec; color:var(--bad); }}
  table {{ width:100%; border-collapse:collapse; background:#fff; border:1px solid var(--line); border-radius:8px; overflow:hidden; }}
  th,td {{ text-align:left; padding:8px 10px; border-bottom:1px solid var(--line); vertical-align:top; }}
  th {{ background:#eef3f8; font-size:11px; text-transform:uppercase; letter-spacing:.05em; color:var(--muted); }}
  tr:last-child td {{ border-bottom:0; }}
  .mono, code {{ font-family:ui-monospace,Consolas,monospace; font-size:11px; word-break:break-all; }}
  .chain {{ margin-top:20px; padding:12px 16px; border-radius:8px; font-weight:600; }}
  .chain.ok {{ background:#e7f6ee; color:var(--ok); border:1px solid #b7e4c7; }}
  .chain.bad {{ background:#fdecec; color:var(--bad); border:1px solid #f5c2c0; }}
  .chain small {{ display:block; font-weight:400; margin-top:4px; }}
  ol.timeline {{ list-style:none; padding:0; margin:0; background:#fff; border:1px solid var(--line); border-radius:8px; }}
  ol.timeline li {{ padding:10px 14px; border-bottom:1px solid var(--line); border-left:3px solid transparent; }}
  ol.timeline li:last-child {{ border-bottom:0; }}
  ol.timeline li.bad {{ border-left-color:var(--bad); background:#fff7f6; }}
  ol.timeline li.warn {{ border-left-color:var(--warn); background:#fffaf3; }}
  .tl-ts {{ color:var(--muted); font-family:ui-monospace,Consolas,monospace; font-size:11px; margin-right:8px; }}
  .tl-detail {{ color:var(--muted); font-size:12px; word-break:break-word; }}
  footer {{ margin-top:40px; color:var(--muted); font-size:11px; }}
  @media print {{ body {{ background:#fff; }} .wrap {{ padding:0; }} }}
</style>
</head>
<body><div class="wrap">
<header>
  <div><h1>ALETHEIA <span>OS FORENSIC REPORT</span></h1>
  <div class="sub">Generated {_e(data['generated_at'])} · offline verifiable · chain algorithm {_e(chain.get('algo', 'A'))}</div></div>
  <div class="sub">Report for <strong>{_e(case['case_id'])}</strong></div>
</header>

<div class="grid">
  <div class="card"><div class="k">Examiner</div><div class="v" style="font-size:15px">{_e(case.get('examiner'))}</div></div>
  <div class="card"><div class="k">Evidence items</div><div class="v">{summary.get('evidence_count', len(data.get('evidence', [])))}</div></div>
  <div class="card"><div class="k">Verified</div><div class="v">{summary.get('verified', 0)}</div></div>
  <div class="card"><div class="k">Mismatched</div><div class="v">{summary.get('mismatched', 0)}</div></div>
</div>

<div class="chain {chain_class}">Custody chain: {chain_text}
  <small>{chain_line}</small>
  <small>{cp_text}</small>
</div>

<h2>Case overview</h2>
<table><tbody>
  <tr><th>Case ID</th><td><code>{_e(case['case_id'])}</code></td><th>Created</th><td>{_e(case.get('created_at', ''))}</td></tr>
  <tr><th>Examiner</th><td>{_e(case.get('examiner'))}</td><th>Chain algorithm</th><td>{_e(chain.get('algo', 'A'))} ({'BLAKE2b-256' if str(chain.get('algo')) == 'B' else 'SHA-256'})</td></tr>
  <tr><th>Case directory</th><td colspan="3" class="mono">{_e(case.get('root', ''))}</td></tr>
</tbody></table>

<h2>Evidence — verification match / mismatch</h2>
<table><thead><tr><th>ID</th><th>Size / acquired</th><th>Status</th><th>Digests</th><th>Destination</th><th>Source / identity / protection</th></tr></thead>
<tbody>{''.join(ev_rows) or '<tr><td colspan="6">No evidence</td></tr>'}</tbody></table>

<h2>Event timeline</h2>
<ol class="timeline">{''.join(timeline_rows) or '<li>No events</li>'}</ol>

<h2>Chain of custody</h2>
<table><thead><tr><th>Seq</th><th>Time</th><th>Actor</th><th>Event</th><th>Subject</th><th>Detail</th><th>Hash</th></tr></thead>
<tbody>{''.join(custody_rows) or '<tr><td colspan="7">No events</td></tr>'}</tbody></table>

<h2>Integrity checkpoints</h2>
<table><thead><tr><th>#</th><th>Time</th><th>Entries</th><th>Result</th><th>Chain hash</th></tr></thead>
<tbody>{''.join(cp_rows) or '<tr><td colspan="5">No checkpoints</td></tr>'}</tbody></table>

<h2>Evidence protection state</h2>
<table><thead><tr><th>Device</th><th>State</th><th>Updated</th></tr></thead>
<tbody>{''.join(prot_rows) or '<tr><td colspan="3">No protection changes recorded</td></tr>'}</tbody></table>

<footer>ALETHEIA OS · Case {_e(case['case_id'])} · Source directory {_e(case.get('root', ''))} · This report is generated from the case database; recompute the chain with <code>aletheia custody-check</code> (or <code>chain_check</code>) to check for inconsistent links. The hash chain is not signed or externally anchored.</footer>
</div></body></html>"""


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate a ALETHEIA OS case report")
    ap.add_argument("--case-dir", required=True)
    ap.add_argument("--format", choices=("html", "json"), default="html")
    ap.add_argument("--out")
    args = ap.parse_args(argv)

    data = build_report(args.case_dir)
    text = render_html(data) if args.format == "html" else json.dumps(data, indent=2)

    if args.out:
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"report written: {args.out}")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
