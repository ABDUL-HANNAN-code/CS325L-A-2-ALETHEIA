# ALETHEIA OS IPC and line protocols

All inter-process text uses newline-terminated ASCII records with `|` as the
field separator. Writers sanitise text fields (`|`, CR and LF become `;`) and
truncate to fixed buffer sizes, so a field never contains the separator.
FIFOs live under `<case-dir>/runtime/`:

* `runtime/evidence.fifo` — evidence requests from `aletheia` to
  `aletheia-verify`.
* `runtime/custody.fifo` — audit events from `aletheia`, `aletheia-verify`
  and `protect_ctl` to `custodyd`.

FIFO writers use a timed non-blocking open/write (`open_fifo_writer`) and
close after each record; a missing or wedged reader returns an error after
the timeout rather than hanging the CLI. `ensure_runtime` creates the
runtime directory and both FIFOs with `mkfifo` when missing.

## Pipes

| Pipe | Producer → consumer | Records |
| :--- | :--- | :--- |
| **P1** | `acq_worker` → `aletheia acquire` (worker fd 3) | `PROGRESS|<bytes>|<total>`, `RESULT|OK|<sha256>|<bytes>|<dest>`, `RESULT|PARTIAL|<sha256>|<bytes>|<partial-path>`, `RESULT|FAIL||||<error>` |
| **P2** | `verify_worker` → `aletheia-verify` | `PROGRESS|<bytes>|<total>`, `RESULT|OK|<sha256>|<blake2b-256>|<bytes>`, `RESULT|FAIL||||<error>` |
| **P3** | `chain_check` → `custodyd` (`--json`) | JSON object, or the plain `CHAIN|...` line when `--json` is not used |

## `custody.fifo` — audit events

Request line:

```text
EVENT|<actor>|<event>|<subject>|<detail>
```

`custodyd` validates at least 4 fields (`EVENT` + actor + event + subject)
and appends the row through `db_append_event()`. The hash link is:

```text
hash = H( prev_hash | ts | actor | event | subject | detail )
```

where `H` is SHA-256 when the case `chain_algo` is `A`, or BLAKE2b-256 when
it is `B`; `prev_hash` of the first event is 64 zeroes. `ts` is UTC ISO-8601
with milliseconds.

Events emitted by the current code include:

| Actor | Event | Meaning |
| :--- | :--- | :--- |
| `aletheia` | `CASE_OPENED` | case initialised (`db_case_init`) |
| `aletheia` | `EVIDENCE_ACQUIRED` | complete acquisition; detail includes `sha256=...;bytes=...;algo=...;source=...;source_type=...;source_size=...;source_identity=...;protection=...;dest=...` |
| `aletheia` | `ACQUISITION_PARTIAL` | interrupted acquisition; output kept as `*.partial` (`status=partial`) |
| `aletheia` | `ACQUISITION_FAILED` | failed acquisition (no complete image) |
| `aletheia-verify` | `EVIDENCE_VERIFIED` | image digest and size match the acquisition record |
| `aletheia-verify` | `VERIFICATION_MISMATCH` | image content differs from the acquisition record (tamper detected) |
| `aletheia-verify` | `VERIFICATION_FAILED` | operational failure (worker error, missing image, interrupted): **not** tamper |
| `protect_ctl` | `DEVICE_PROTECTED` / `DEVICE_UNPROTECTED` (when `--db`/`--case` given; `status` is not journaled) | block-device protection state change/check |

If `custodyd` is not running, the sender appends the event to the journal itself
and logs a warning, so the chain stays complete.

## `evidence.fifo` — verification requests

Request line:

```text
EVIDENCE|<case-dir>|<case-id>|<id>|<image-path>|<size>|<sha256>|<status>
```

`aletheia acquire` sends this with `status=complete` (timeout 600 ms) after a
successful image save unless `--no-verify` is given. `aletheia verify` sends
the same record for an existing evidence row (timeout 400 ms), auto-starting
`aletheia-verify` in the background if nobody is listening, then polls
`case.db` for a final state (`verified`, `mismatch`, `failed`) up to
`--timeout` seconds (default 300).

`aletheia-verify` rejects a request when the case directory/ID differ from
its own, when `status != complete`, when the evidence ID is unknown, or
when the image is unreadable (the last case records `VERIFICATION_FAILED`
`operational failure: image missing: ...`).

## Worker and service console lines

| Producer | Line | Notes |
| :--- | :--- | :--- |
| `aletheia acquire` | `ACQ %3d%%  <bytes> / <total> bytes` | progress while reading P1 |
| `aletheia acquire` | `ACQUIRED|<id>|<sha256>|<bytes>|<dest>` | exit 0 |
| `aletheia acquire` | `ACQUIRE-PARTIAL|<id>|<partial-dest>|<bytes>` | exit 2; image kept as `*.partial` |
| `aletheia acquire` | `ACQUIRE-FAILED|<id>|<error>` | exit 1 |
| `aletheia verify` | `VERIFY|<id>|<status>|expected=<sha>|actual=<sha>|blake2b=<hex>` | exit 0 verified, 1 mismatch, 2 failed |
| `aletheia-verify` | `VERIFY-START|<id>|<image>|algo=<A\|B>|size=<n>` | before forking the worker |
| `aletheia-verify` | `VERIFY|<id>|<status>|expected=<sha>|actual=<sha>|blake2b=<hex>|bytes=<n>` | per handled request; exit code per request |
| `aletheia-verify` | `VERIFY|<id>|failed|expected=<sha>|actual=||<detail>` | operational failure variant |
| `chain_check` | `CHAIN|valid|<entries>|<tail>|algo=<A\|B>` | exit 0 |
| `chain_check` | `CHAIN|broken|<seq>|<expected>|<found>|algo=<A\|B>` | exit 1 |
| `chain_check --json` | JSON `{valid, entries, broken_seq, expected, found, tail, algo}` | consumed by `custodyd` and `aletheia custody-check --json` |
| `aletheia status` | human summary or `--json` document | includes evidence, chain, checkpoints, protection |
| `aletheia custody-check` | `CHAIN|...` or JSON; non-zero on broken chain | independent check of the journal |
| `aletheia protect` / `protect_ctl` | `PROTECT|<device>|<on\|off\|status>|<state>|...` | state from sysfs + DB |

`runtime/progress.json` is updated by `aletheia acquire` and read by the GUI,
dashboard (`/api/progress`) and `aletheia status`; it contains the current
evidence ID, status (`running`, `complete`, `partial`, `failed`), bytes and
total size.

## Exit status summary

| Program | 0 | 1 | 2 |
| :--- | :--- | :--- | :--- |
| `chain_check` | chain valid | chain broken | usage/I/O error |
| `aletheia verify` | verified | mismatch | operational failure / timeout |
| `aletheia-verify` (one-shot request) | verified | mismatch | failed/interrupted |
| `verify_worker` | digests computed | failure | interrupted (SIGINT/SIGTERM) |
| `aletheia acquire` | complete | failed | partial (interrupted, `.partial` kept) |
| `acq_worker` | `RESULT|OK` | failure | `RESULT|PARTIAL` |
| `custodyd` | drained queue + final checkpoint | fatal startup error | — |
| `protect_ctl` | sysfs write/read succeeded | unsupported/unwritable device | usage error |

## Environment variables

| Variable | Used by | Meaning |
| :--- | :--- | :--- |
| `ALETHEIA_BIN` | dashboard server, Qt GUI | explicit path to the `aletheia` binary (default: sibling `build/aletheia`) |
| `ALETHEIA_ROOT` | Qt GUI | cases root directory when `--cases-root` is not given (defaults to `./cases`) |

## Database messages and statuses

Evidence statuses: `complete` (acquired, not yet verified), `verified`
(match), `mismatch` (tamper), `failed` (operational verification failure),
`partial` (interrupted acquisition). When verification succeeds, both
`verified_sha256` is filled; `blake2b` is the reference digest, set by the
first successful verification and never replaced. On mismatch the actual computed
SHA-256 is stored in `verified_sha256` with `verified_at` set; on operational
failure `verified_sha256` stays empty, `status=failed`, and only
`VERIFICATION_FAILED` is journaled. Reports and the GUI derive
MATCH/MISMATCH from `verified_sha256 == sha256`, so an operational failure
is never shown as tampering.
