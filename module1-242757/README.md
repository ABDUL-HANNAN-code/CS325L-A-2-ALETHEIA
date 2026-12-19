# Module 1 — Verification, reporting and dashboard (Abdul Sami Umer, 242757)

Member 1 owns image verification, the offline report generator, the local web
dashboard, the verification tab of the shared Qt GUI and the xv6 `fcrc`
syscall.

## Files

| Path | Purpose |
| :--- | :--- |
| `src/verify_worker.c` | Digest worker: SHA-256 + BLAKE2b-256; algorithm A sequential, B parallel two threads (512 KiB stacks, `sem_done`, result mutex) |
| `src/aletheia_verify.c` | Verification service: reads `runtime/evidence.fifo`, forks/execs `verify_worker` per image, reads pipe P2, updates SQLite, sends audit events on `custody.fifo` |
| `report/report.py` | Offline JSON/HTML report generator (reads `case.db` directly, recomputes chain) |
| `dashboard/server.py` | Stdlib HTTP server bound to `127.0.0.1`, CSRF header/Host checks, `/api/*` endpoints |
| `dashboard/static/` | `index.html`, `app.js`, `app.css` dashboard UI |
| `tests/test_report.py` | 8 unit tests for chain verification and HTML escaping/reporting |
| `tests/test_server.py` | 5 unit tests for loopback binding, traversal rejection, POST CSRF guard |

Shared GUI files for this module: `app/verificationtab.cpp/.h`,
`app/mainwindow.cpp/.h` (built through `app/aletheia.pro`).

## CLI and protocol

```text
build/verify_worker --image PATH --progress-fd FD [--algo A|B] [--chunk N]
build/aletheia-verify --db PATH --case ID --evidence-fifo FIFO --custody-fifo FIFO [--algo A|B] [--once]
python3 module1-242757/dashboard/server.py --cases-root DIR [--port 8484]
python3 module1-242757/report/report.py   (also via: build/aletheia report CASE --format html|json --out FILE)
```

`aletheia verify CASE ID` sends:

```text
EVIDENCE|<case-dir>|<case-id>|<id>|<image>|<size>|<sha256>|<status>
```

on `runtime/evidence.fifo`, auto-starting `aletheia-verify` if needed, then
waits for the DB status to become `verified`, `mismatch` or `failed`.

Worker output on pipe P2:

```text
PROGRESS|<bytes>|<total>
RESULT|OK|<sha256>|<blake2b-256>|<bytes>
RESULT|FAIL||||<error>
```

Verification outcome:

* Both digests match acquisition record and size → `status=verified`,
  event `EVIDENCE_VERIFIED`, exit 0.
* Digest/size differs (e.g. truncated or modified image) → `status=mismatch`,
  actual digest stored in `verified_sha256`, event `VERIFICATION_MISMATCH`,
  exit 1.
* Worker error, missing image or SIGTERM/SIGINT to the service → `status=failed`,
  `verified_sha256` empty, event `VERIFICATION_FAILED` with
  `operational failure: ...` detail (never tamper), exit 2.

## Signals and threads

* `verify_worker`: two hash threads with 512 KiB stacks (`pthread_attr_setstacksize`);
  `sem_done` counts completions and a mutex guards the shared result. SIGINT/SIGTERM
  stop early, emit `RESULT|FAIL||||interrupted`, exit 2; SIGPIPE ignored.
* `aletheia-verify`: SIGINT/SIGTERM forward SIGTERM to the running worker
  (`kill(child, SIGTERM)`), record the operational failure and exit; SIGPIPE
  ignored. `waitpid` reaps each worker.

## Reports, dashboard and GUI

* `aletheia report` renders JSON or self-contained HTML: case header, summary
  counts, evidence table with MATCH/MISMATCH/PARTIAL/FAILED and digests,
  event timeline, checkpoint list, and evidence protection state. User text
  is HTML-escaped.
* Dashboard endpoints: `GET /api/cases`, `/api/case?case=...`, `/api/progress`,
  `/api/report?case=...&format=json|html[&download=1]`; POST `/api/acquire`,
  `/api/verify`, `/api/check`, `/api/protect`, `/api/daemon` require
  `X-Aletheia: 1` and a loopback `Host`. The server rejects any
  `--bind`/external bind argument and only listens on `127.0.0.1`.
* Qt tab `Member 1 · Verification & Reports (242757)`: evidence overview,
  match/mismatch verdict, digests, event timeline, report download button,
  "Verify selected evidence" action.

## xv6 contribution

* `xv6/fcrc.c` — kernel `fcrc(path, &crc)`: walks the file via `readi()`,
  computes IEEE CRC32 and copies it out with `copyout()`.
* `xv6/vcheck.c` — test program printing `vcheck: PASS`; `patches/member1.patch`
  contains only this syscall.

## Tests

```sh
make test          # includes module1 unit tests + integration suite
make xv6-test      # vcheck README, vcheck cat
```

Last run: 13 Python unit tests OK; integration `verification service and
CLI`, `tamper detection`, `interrupted verification...`, `reports`,
`dashboard API` passed; `vcheck: PASS` in QEMU.

## Commit ownership

Member 1 must commit `module1-242757/` (and their xv6 pieces) from their own
GitHub account; see `handoffs/member-1-abdul-sami.md`.
