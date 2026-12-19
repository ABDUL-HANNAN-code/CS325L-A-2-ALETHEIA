# Module 3 — Evidence acquisition (Muhammad Ahmed, 242727)

Member 3 owns the `aletheia` CLI orchestrator, the acquisition worker, source
identity/destination collision checks, the acquisition tab of the shared Qt
GUI, the M6 experiment harness, and the xv6 `diskreads` syscall.

## Files

| Path | Purpose |
| :--- | :--- |
| `src/aletheia.c` | CLI: `init`, `acquire`, `verify`, `verify-service`, `daemon`, `custody-check`, `status`, `report`, `protect`, `dashboard`, `gui` |
| `src/acq_worker.c` | Acquisition worker: algorithm A single-thread loop; algorithm B reader thread (1 MiB stack) + writer thread + 4-slot × 1 MiB ring buffer (`sem_empty`, `sem_full`, mutex) |
| `src/identity.c/.h` | Canonical source identity, supported source types, destination collision checks, `/sys/block/<disk>/aletheia_protected` inspection |
| `tests/` | Module test scripts (source identity lives in `tests/test_source_identity.sh` at repo root) |

Shared GUI files: `app/acquisitiontab.cpp/.h`. Experiment harness:
`graphs/experiment.py`, `graphs/gen_journal.c`, `graphs/run_experiments.sh`.

## CLI

```text
aletheia init <case-dir> --case-id ID --examiner NAME [--chain-algo A|B]
aletheia acquire <case-dir> <source> --id ID [--label TEXT] [--algo A|B]
                [--allow-unprotected] [--no-verify] [--block-size N] [--ring-slots N]
aletheia verify <case-dir> <evidence-id> [--algo A|B] [--timeout N]
aletheia verify-service <case-dir> [--algo A|B] [--once]
aletheia daemon <case-dir> [--interval SECONDS]
aletheia custody-check <case-dir> [--algo A|B] [--json]
aletheia status <case-dir> [--json]
aletheia report <case-dir> [--format html|json] [--out FILE]
aletheia protect [--case <case-dir>] <device> on|off|status
aletheia dashboard [--cases-root DIR] [--port PORT]
aletheia gui [--cases-root DIR]
```

`aletheia` locates sibling binaries in the same directory as itself.

## Acquisition flow and IPC

```text
aletheia acquire ── fork/exec, P1 pipe (worker fd 3) ──► acq_worker
     │  SIGINT/SIGTERM ── forward SIGTERM ──► worker
     │  ◄── PROGRESS|<bytes>|<total>, RESULT|OK|<sha>|<bytes>|<dest>
     │                 or RESULT|PARTIAL|<sha>|<bytes>|<partial>
     │                 or RESULT|FAIL||||<error>
     ├── writes runtime/progress.json, evidence row, custody.fifo event
     └── evidence.fifo: EVIDENCE|<case-dir>|<case-id>|<id>|<image>|<size>|<sha>|<status>
```

Before forking the worker, `aletheia acquire`:

1. Checks the destination and `<dest>.partial` do not exist.
2. Resolves the source with `realpath`; rejects missing paths, unsupported
   types (directory, FIFO, socket, etc.), and any destination that resolves to
   the same inode as the source (including symlinks and hard links).
3. For block-device sources, checks `/sys/block/<disk>/aletheia_protected`:
   missing or `0` → refuses with `refusing unprotected block source` before
   opening the device, unless `--allow-unprotected` is passed (tests only).
4. Determines total size and records source identity
   (`file;<realpath>;size=...;...` / `block;...;protection=...`).

Outcomes: `complete` → `ACQUIRED|<id>|<sha256>|<bytes>|<dest>`, exit 0;
interrupted → `*.partial`, `status=partial`, event `ACQUISITION_PARTIAL`,
`ACQUIRE-PARTIAL|...`, exit 2; failure → `status=failed`, event
`ACQUISITION_FAILED`, exit 1. Signals use `sigaction` with `SIGCHLD` reaping
(`waitpid`) and SIGPIPE ignored.

## xv6 contribution

* `xv6/bio.c` — increments a global counter under `bcache.lock` on each
  `bread()` cache miss.
* `xv6/diskreads.c` — `diskreads()` returns the counter.
* `xv6/acqstat.c` — test program printing `acqstat: PASS`;
  `patches/member3.patch` contains only this syscall.

## Experiments (M6)

`make experiments` runs the three A/B experiments and writes real measured
CSVs/PNGs under `graphs/` (see `graphs/README.md` and `docs/experiments.md`).
Summary: verification B 1.3–1.4× faster; chain check B ~1.3× faster at large
journals; acquisition B ~1.0–1.1× faster (copy-bound).

## Tests

```sh
make test                   # acquisition A/B, interrupted acquisition, source identity
make xv6-test               # acqstat
bash tests/test_source_identity.sh
```

Last run: integration sections `acquisition (algorithms A and B)`,
`interrupted acquisition (SIGINT -> .partial)` passed; identity suite passed;
`acqstat: PASS` in QEMU.

## Commit ownership

The module 3 folder is authored under Muhammad Ahmed's git identity; see
`CONTRIBUTORS.md`.
