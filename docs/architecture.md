# ALETHEIA OS architecture

ALETHEIA OS is a small Linux forensic workstation made of cooperating
processes, threads, FIFOs, pipes and an SQLite case database, plus a Qt 6
desktop GUI, a local-only web dashboard, an xv6 teaching-kernel add-on and a
Linux block-layer protection patch.

## Component map

| Component | Source | Role |
| :--- | :--- | :--- |
| `aletheia` | `module3-242727/src/aletheia.c` | CLI orchestrator: `init`, `acquire`, `verify`, `verify-service`, `daemon`, `custody-check`, `status`, `report`, `protect`, `dashboard`, `gui` |
| `acq_worker` | `module3-242727/src/acq_worker.c` | Acquisition worker forked/exec'd by `aletheia acquire`; algorithms A and B |
| `identity.c/.h` | `module3-242727/src/` | Canonical source identity, source-type detection, destination-collision checks, sysfs protection check |
| `custodyd` | `module2-242709/src/custodyd.c` | Custody daemon: FIFO listener thread + detached checkpoint thread |
| `chain_check` | `module2-242709/src/chain_check.c` | Standalone hash-chain verifier forked/exec'd by `custodyd` |
| `db.c/.h` | `module2-242709/src/` | SQLite schema, case/evidence/custody/checkpoint/protection helpers, hash-chain link computation |
| `protect_ctl` | `module2-242709/tools/protect_ctl.c` | Writes `/sys/block/<disk>/aletheia_protected`, records state and audit event |
| `aletheia-verify` | `module1-242757/src/aletheia_verify.c` | Verification service: reads `evidence.fifo`, forks/execs `verify_worker`, writes audit events |
| `verify_worker` | `module1-242757/src/verify_worker.c` | Parallel digest worker (SHA-256 + BLAKE2b-256); algorithms A and B |
| `report.py` | `module1-242757/report/report.py` | Offline JSON/HTML report generator |
| `server.py` + `static/` | `module1-242757/dashboard/` | Local-only web dashboard (`127.0.0.1`) |
| `aletheia-gui` | `app/` | Shared Qt 6 main window with three member tabs (`aletheia.pro`) |
| shared library | `common/` | Helpers, FIFO line protocol, SHA-256, BLAKE2b-256 |
| xv6 add-on | `xv6/` | `fcrc`, `protect`, `diskreads` syscalls and `vcheck`, `ptest`, `acqstat` |
| kernel patch | `extra-feature/kernel/aletheia-protect.patch` | Linux 6.12 `aletheia_protected` per-disk flag + sysfs + write/discard guards |

All binaries are built into `build/`; scripts discover sibling binaries from
the `build/` directory. `ALETHEIA_BIN` can override the binary used by the
dashboard.

---

## Process and IPC topology

```text
                    P1 pipe (progress + RESULT)
  aletheia acquire ───────────────────────────────► acq_worker
       │  fork + exec                                   │
       │                                                └─ algo A (single thread) or B (ring buffer)
       │
       │  evidence.fifo (timer 600 ms)
       ├───────────────────────────────────────────►  aletheia-verify
       │                                                │  reads EVIDENCE|... request
       │                                                │  fork + exec + P2 pipe
       │                                                └──────────────► verify_worker
       │                                                                   ├─ SHA-256 thread (512 KiB)
       │                                                                   └─ BLAKE2b-256 thread (512 KiB)
       │
       │  custody.fifo (EVENT|actor|event|subject|detail)
       └───────────────────────────────────────────►  custodyd
                                                        │ listener thread ── queue (1024 slots)
                                                        │                       │ sem_pending / sem_qspace
                                                        │ journal mutex ◄────── ┘
                                                        │
                                                        │ detached checkpoint thread (256 KiB stack)
                                                        │ fork + exec + P3 pipe
                                                        └──────────────► chain_check
                                                                           └─ CHAIN|valid|... / CHAIN|broken|...
```

`aletheia-verify` and `protect_ctl` also write `EVENT|...` audit lines to
`custody.fifo`; all writers use non-blocking timed FIFO sends so a stopped
daemon cannot hang the CLI.

### Member 1 — verification service

* `aletheia-verify --db PATH --case ID --evidence-fifo FIFO --custody-fifo FIFO [--algo A|B] [--once]`
* Reads newline-terminated requests from `evidence.fifo`:

  ```text
  EVIDENCE|<case-dir>|<case-id>|<id>|<image>|<size>|<sha256>|<status>
  ```

* Rejects requests for another case, a non-`complete` status, unknown
  evidence IDs, or a missing image (recording an operational failure).
* For each valid request: forks and execs `verify_worker --image PATH
  --progress-fd FD --algo A|B`; the worker reports over pipe **P2**
  (`PROGRESS|<bytes>|<total>`, `RESULT|OK|<sha256>|<blake2b>|<bytes>|...`,
  `RESULT|FAIL|...`); the service `waitpid()`s, compares digests and size,
  updates `evidence.status` (`verified`, `mismatch`, or `failed`), writes an
  audit event on `custody.fifo`, and prints `VERIFY|<id>|<status>|...`.
  `--once` exits after one handled request.
* On SIGINT/SIGTERM: forwards SIGTERM to the running worker, waits for it,
  marks the evidence `status=failed` (`VERIFICATION_FAILED`, detail
  `operational failure: interrupted...`) and never classifies an interrupted
  run as tampering. SIGPIPE is ignored.
* `verify_worker` exit status: 0 if hashed successfully; on SIGINT/SIGTERM it
  closes the pipe, reports `RESULT|FAIL||||interrupted` and exits non-zero.

### Member 2 — chain of custody and case service

* `custodyd --db PATH --case ID --fifo FIFO [--interval SECONDS] [--algo A|B]`
  (normally started via `aletheia daemon`).
* Listener thread (default stack) reads `EVENT|actor|event|subject|detail`
  lines from `custody.fifo`, splits/validates fields, and pushes each raw
  line into a bounded 1024-slot queue guarded by `sem_pending`, `sem_qspace`
  and a queue mutex. Invalid lines are logged and skipped.
* Main/journal consumer takes lines with `sem_pending`, takes the journal
  mutex and database mutex, parses fields, and calls `db_append_event()`
  which links `hash = H(prev_hash | ts | actor | event | subject | detail)`
  with the case algorithm (SHA-256 for A, BLAKE2b-256 for B), then COMMITs
  (WAL, `synchronous=FULL`). It then releases `sem_qspace`.
* Detached checkpoint thread (256 KiB stack) sleeps `interval` seconds and
  forks/execs `chain_check --db PATH --case ID --algo A|B --json`, reads the
  child's stdout through pipe **P3** and `waitpid()`s it. It then stores a
  row in `checkpoints` (`ts`, `entries`, `chain_hash`, `result` =
  `valid`/`broken`/error) and logs a summary. `sem_ck_done` synchronises
  shutdown.
* Signals: SIGTERM/SIGINT set a stop flag. The listener swaps its FIFO
  descriptor for a read-only one and unlinks the name, so new senders write to
  the journal themselves, and reads until end-of-file (3 s limit). The main loop
  journals the queue meanwhile, and a **final checkpoint** is recorded before
  the database closes. No event that was already sent is lost. SIGUSR1 logs the
  current journal entry count and tail hash (read under the journal mutex).
  SIGPIPE is ignored.
* `chain_check` recomputes every link from the first row (prev = 64 zeroes),
  checks stored `prev_hash` and `hash` against the recomputed values, and
  exits 0 (valid), 1 (broken) or 2 (error). It prints `CHAIN|valid|...` or
  `CHAIN|broken|<seq>|<expected>|<found>|algo=...`; `--json` emits a JSON
  object with `valid`, `entries`, `broken_seq`, `expected`, `found`, `tail`,
  `algo`.
* `protect_ctl [--db PATH --case ID] <device> on|off|status` writes
  `/sys/block/<disk>/aletheia_protected` (`1`/`0`), records `protection`
  table state and appends an audit event to `custody.fifo` when a case is
  given. On kernels without the attribute it reports that protection is
  unsupported and exits non-zero.

### Member 3 — acquisition

* `aletheia init <case-dir> --case-id ID --examiner NAME [--chain-algo A|B]`
  creates the directory, `case.db` and the `cases` row; a conflicting case ID
  in an existing database is rejected.
* `aletheia acquire <case-dir> <source> --id ID [--label TEXT] [--algo A|B]
  [--allow-unprotected] [--no-verify]`:
  * Resolves the source to its canonical real path (identity is recorded in
    `source_identity` and the journal detail).
  * Rejects unsupported source types (directories, FIFOs, etc.), missing
    sources, existing destinations/partials, and any case where the
    destination resolves to the same file as the source (same inode), even
    through symlinks or hard links.
  * For block devices, reads `/sys/block/<disk>/aletheia_protected`: if the
    attribute is missing or `0`, acquisition refuses before opening the
    device (fail closed) unless `--allow-unprotected` is given (tests only).
  * Creates FIFOs if needed, forks and execs `acq_worker --source PATH --dest
    PATH --size N --algo A|B --progress-fd FD` with pipe **P1**, forwards
    SIGINT/SIGTERM as SIGTERM to the worker, reaps it (`waitpid`, also
    handled via SIGCHLD), rebuilds the SHA-256 digest from worker output or
    its own progress tracking, renames/keeps the image, inserts the
    `evidence` row (`status` = `complete`, `partial` or `failed`), and
    writes `EVIDENCE_ACQUIRED` / `ACQUISITION_PARTIAL` /
    `ACQUISITION_FAILED` to `custody.fifo`.
  * On success prints `ACQUIRED|<id>|<sha256>|<bytes>|<dest>` and sends the
    evidence request on `evidence.fifo` so a listening `aletheia-verify` can
    verify it. On interrupt it prints `ACQUIRE-PARTIAL|...`, keeps the file
    named `*.partial`, and exits 2. A failed acquisition leaves no complete
    image.
  * Writes live progress to `runtime/progress.json` for the GUI/dashboard.
* `acq_worker`:
  * Algorithm **A**: one thread reads the source and writes the destination
    in a loop.
  * Algorithm **B**: reader thread (1 MiB stack) fills a 4-slot × 1 MiB ring
    buffer and writer thread drains it; `sem_empty`/`sem_full` count free
    and filled slots and a mutex guards ring indices/counters.
  * Signals: SIGINT/SIGTERM stop the copy, flush/`fsync` and close the
    destination, rename it to `<dest>.partial`, emit
    `RESULT|PARTIAL|...` and exit; SIGPIPE ignored.
  * Progress: `PROGRESS|<bytes>|<total>` at most once per second; final
    lines are `RESULT|OK|<sha256>|<bytes>|<dest>`,
    `RESULT|PARTIAL|<sha256>|<bytes>|<partial-path>` (after closing and
    renaming the destination to `<dest>.partial`), or
    `RESULT|FAIL||||<error>`.

---

## Threads and stack sizes (M4)

| Process | Thread | Stack | Notes |
| :--- | :--- | :--- | :--- |
| `verify_worker` | SHA-256 worker, BLAKE2b worker (B) or sequential worker (A) | 512 KiB each (`pthread_attr_setstacksize`) | joined by main; `sem_done` counts finished threads; result struct guarded by mutex |
| `custodyd` | listener thread | default | reads FIFO, pushes to bounded queue (1024 slots) |
| `custodyd` | checkpoint thread | 256 KiB, **detached** | periodic `chain_check` fork/exec; `sem_ck_done` signals completion |
| `acq_worker` | reader thread (B) | 1 MiB (`pthread_attr_setstacksize`) | fills 4 × 1 MiB ring slots; writer is main thread |

## Synchronisation primitives (M5)

| Primitive | Where | Protects |
| :--- | :--- | :--- |
| `sem_t sem_done` + `pthread_mutex_t lock` | `verify_worker.c` | thread completion count; shared digest/result struct |
| `sem_t g_pending`, `sem_t g_qspace` | `custodyd.c` | queue item count and free space |
| `pthread_mutex_t g_q_lock`, `g_db_lock` | `custodyd.c` | queue head/tail; database + journal tail consistency |
| `sem_t g_ck_done` | `custodyd.c` | final checkpoint completion before exit |
| `sem_t sem_empty`, `sem_full` + `pthread_mutex_t lock` | `acq_worker.c` | ring buffer slots and shared error/byte counters |

Signal handlers set `volatile sig_atomic_t` flags that the service loops
poll while waiting with timeouts, so all database/FIFO work stays outside
the handler.

## Signals (M3)

| Process | Signal | Action |
| :--- | :--- | :--- |
| `aletheia acquire` | SIGINT / SIGTERM | forwards SIGTERM to `acq_worker`; worker finalises `.partial`; parent records `partial` |
| `aletheia` | SIGCHLD | reaps worker, stores status (`waitpid(..., WNOHANG)`) |
| `aletheia` | SIGPIPE | ignored |
| `aletheia-verify` | SIGINT / SIGTERM | forwards SIGTERM to `verify_worker`; records `failed` + `VERIFICATION_FAILED` (`operational failure: interrupted`), never `mismatch` |
| `aletheia-verify` | SIGPIPE | ignored; FIFO errors are logged/returned |
| `verify_worker` | SIGINT / SIGTERM | flushes pipe result, exits non-zero |
| `custodyd` | SIGTERM / SIGINT | closes the FIFO to new senders, journals everything already sent, runs final checkpoint, closes DB |
| `aletheia-gui` | SIGINT / SIGTERM / SIGHUP | handler writes a byte to a socket; the event loop stops a running command (`.partial` kept), then `aletheia-verify`, then `custodyd`, and exits 0 |
| `custodyd` | SIGUSR1 | logs journal entry count and tail hash |
| `custodyd` | SIGPIPE | ignored |
| `acq_worker` | SIGINT / SIGTERM | stops copy, fsyncs/closes, renames output to `.partial`, emits `RESULT|PARTIAL` |
| `acq_worker` | SIGPIPE | ignored |

## SQLite schema

`case.db` lives inside the case directory; WAL mode and `synchronous=FULL`
are enabled so committed evidence and custody rows survive crashes. Tables:

| Table | Key columns |
| :--- | :--- |
| `cases` | `case_id` PK, `examiner`, `created_at`, `root`, `chain_algo` (`A` SHA-256 / `B` BLAKE2b-256) |
| `evidence` | `(case_id, id)` PK, `label`, `source`, `dest`, `size`, `status`, `sha256`, `verified_sha256`, `blake2b`, `acquired_at`, `verified_at`, `source_identity`, `protection` |
| `custody` | `seq` INTEGER PK AUTOINCREMENT, `case_id`, `ts`, `actor`, `event`, `subject`, `detail`, `prev_hash`, `hash`, `algo`; index `idx_custody_case(case_id, seq)` |
| `checkpoints` | `id` INTEGER PK AUTOINCREMENT, `case_id`, `ts`, `entries`, `chain_hash`, `result` |
| `protection` | `device` PK, `state`, `updated_at` |

Evidence status values: `complete`, `verified`, `mismatch`, `partial`,
`failed`. On verification mismatch the actual computed digest is stored in
`verified_sha256` (non-empty) with `status=mismatch`; on operational failure
`verified_sha256` is empty, `status=failed`, and the audit event is
`VERIFICATION_FAILED`. Reports, the GUI and dashboard derive
MATCH/MISMATCH from `verified_sha256 == sha256` so a failed run is never
shown as tampering.

## GUI and dashboard (M7)

The shared Qt 6 application (`app/aletheia.pro`, `app/mainwindow.*`) has a
case selector and three tabs:

1. **Verification & Reports (Member 1):** evidence overview counts,
   verification match/mismatch verdict and digests, event timeline, report
   HTML download.
2. **Custody & Protection (Member 2):** case list, custody history table,
   chain valid/broken state, last checkpoint time/result, protection state
   and Protect/Unprotect buttons.
3. **Acquisition (Member 3):** source identity and destination, progress
   bar and bytes copied, status (complete/failed/partial), source protection
   toggle, recent acquisition history.

`app/main.cpp --selftest` builds the window, pumps events briefly and exits
(used for headless smoke testing with `QT_QPA_PLATFORM=offscreen`).

The web dashboard (`aletheia dashboard --cases-root DIR [--port PORT]`,
default 8484) is a Python standard-library `ThreadingHTTPServer` bound only
to `127.0.0.1`; `--bind` is rejected. POST endpoints require the
`X-Aletheia: 1` header plus a local `Host` header (and same-origin `Origin`
when present), which blocks cross-site form posts; case names are resolved
against the cases root and path traversal is rejected. GET endpoints:
`/api/cases`, `/api/case`, `/api/progress`, `/api/report`; POST endpoints:
`/api/acquire`, `/api/verify`, `/api/check`, `/api/protect`, `/api/daemon`.
The static UI polls these endpoints.

The offline report (`aletheia report`, `report/report.py`) reads SQLite
directly, recomputes the chain using the case algorithm, and renders JSON
or self-contained HTML with summary, evidence match/mismatch, timeline,
checkpoints and protection history. It does not require the services to be
running.

## xv6 teaching kernel (shared add-on)

`xv6/` is `mit-pdos/xv6-public` plus three syscalls:

* **`fcrc` (Member 1):** `fcrc.c` walks the inode with `readi()`, computes
  CRC32 (IEEE) in the kernel and copies it out with `copyout()`; test
  `vcheck` prints `vcheck: PASS` for `README` and `cat`.
* **`protect` (Member 2):** `protect.c` records an inode number in a
  spinlock-protected table; `sys_write`, `sys_open` with `O_TRUNC`, and
  `sys_unlink` in `sysfile.c` return `-1` for protected inodes; test `ptest`.
* **`diskreads` (Member 3):** `bio.c` increments a counter under
  `bcache.lock` on every `bread()` cache miss; `diskreads.c` returns it;
  test `acqstat` prints `acqstat: PASS`.

## Extra feature: block-layer write protection

`extra-feature/kernel/aletheia-protect.patch` targets Linux 6.12
(Debian 13/trixie):

* `struct gendisk` gains `bool aletheia_protected`; partitions share the
  structure, so they are covered.
* `block/genhd.c` exports the RW sysfs attribute and logs every change.
* `block/bdev.c`: `bdev_open()` refuses write opens with `-EROFS`.
* `block/blk-core.c`: `submit_bio_noacct()` ends any other write request with
  an I/O error. File systems, write-back, `mmap` and stacked devices all pass
  through here, so writes set up before protection are stopped too.
* `block/fops.c` and `block/ioctl.c` give an early `-EROFS` for `write_iter`,
  `fallocate`, discard, secure erase, zero-out and zone commands.
* `protect_ctl` writes `1`/`0` to `/sys/block/<disk>/aletheia_protected`,
  records the state in `protection` and emits an audit event; the GUI and
  dashboard expose Protect/Unprotect. `aletheia acquire` checks the flag on
  block-device sources and fails closed if missing/0.

The patch is a software guard, not a hardware write blocker. See
[`extra-feature/README.md`](../extra-feature/README.md).
