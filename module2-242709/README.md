# Module 2 — Chain of custody and case service (Abdul Hannan Muzaffar, 242709)

Member 2 owns the SQLite case database, the custody daemon, the hash-chain
verifier, the protection control tool, the custody/protection tab of the Qt
GUI, the xv6 `protect` syscall and the Linux block-layer protection patch.

## Files

| Path | Purpose |
| :--- | :--- |
| `src/db.h`, `src/db.c` | SQLite schema and helpers: cases, evidence, custody journal, checkpoints, protection; hash-chain link (`db_append_event`), chain verify (`db_chain_verify`), evidence state updates |
| `src/custodyd.c` | Custody daemon: FIFO listener thread, bounded event queue, journal consumer, detached checkpoint thread (256 KiB stack) that forks/execs `chain_check` |
| `src/chain_check.c` | Standalone chain verifier CLI (`--db`, `--case`, `--algo A|B`, `--json`) |
| `tools/protect_ctl.c` | Writes/reads `/sys/block/<disk>/aletheia_protected`, updates `protection` table and emits `DEVICE_PROTECTED` / `DEVICE_UNPROTECTED` audit events |
| `tests/` | Reserved for member-owned tests (integration tests live in `tests/run_tests.sh`) |

Shared files owned/contributed by this module: `app/custodytab.cpp/.h`,
`xv6/protect.c`, `xv6/ptest.c`, `xv6/sysfile.c` changes,
`extra-feature/kernel/aletheia-protect.patch`.

## Database schema (`case.db`)

WAL mode with `synchronous=FULL` so evidence rows and journal entries survive
a crash. Hash link:

```text
hash = H(prev_hash | ts | actor | event | subject | detail)
```

`H` = SHA-256 for case algorithm A, BLAKE2b-256 for B; first `prev_hash` is
64 zeroes. Tables: `cases`, `evidence`, `custody` (indexed by case, seq),
`checkpoints`, `protection` (full columns in `docs/architecture.md`).

## Processes and IPC

```text
EVENT|actor|event|subject|detail  ──► runtime/custody.fifo ──► custodyd
                                                               ├ listener thread ─► queue[1024] (sem_pending, sem_qspace, mutex)
                                                               ├ main loop ─► db_append_event (journal + DB mutex)
                                                               └ detached checkpoint thread (256 KiB)
                                                                    └─ pipe P3 ─► chain_check --json  (waitpid)
```

* `custodyd --db PATH --case ID --fifo FIFO [--interval SECONDS] [--algo A|B]`
  (started through `aletheia daemon CASE [--interval N]`). Logs
  `custodyd ready: case=... algo=... interval=... fifo=...`.
* Every `interval` seconds (and once at shutdown) the checkpoint thread runs
  `chain_check`, reads `CHAIN|valid|...` or `CHAIN|broken|...` (JSON mode),
  stores `checkpoints(ts, entries, chain_hash, result)` and logs the result.
* Signals: SIGTERM/SIGINT → the FIFO is closed to new senders, every event
  already sent is journaled, the final checkpoint is written and the DB closed
  (`final checkpoint written; shutting down`). A sender that keeps the FIFO
  open is given 3 seconds; SIGUSR1 → log journal entry count and tail hash; SIGPIPE
  ignored.
* One daemon per case: a lock on `runtime/custody.fifo.lock` refuses a second.
* `chain_check` exit codes: 0 valid, 1 broken, 2 error.

## Protection control

```text
build/protect_ctl [--db PATH --case ID] <device> on|off|status
build/aletheia protect [--case CASE] <device> on|off|status
```

* `on` writes `1`, `off` writes `0` to
  `/sys/block/<disk>/aletheia_protected` (resolving partitions to the whole
  disk; `status` reads it). Supported values are `0`/`1`; missing attribute
  → prints `PROTECT|<dev>|unsupported|...` and exits 1.
* With `--db/--case`, updates the `protection` table (`device`, `state`,
  `updated_at`) and sends `DEVICE_PROTECTED` / `DEVICE_UNPROTECTED`
  to `custody.fifo`.
* `extra-feature/kernel/aletheia-protect.patch` (Linux 6.12) adds
  `bool aletheia_protected` to `struct gendisk` and the RW sysfs attribute in
  `block/genhd.c`. Write opens are refused in `bdev_open()` (`block/bdev.c`),
  and `submit_bio_noacct()` (`block/blk-core.c`) stops any other write request
  before it reaches a driver. `block/fops.c` and `block/ioctl.c` add early
  `-EROFS` answers. Partitions inherit the whole-disk flag.

## GUI tab

`Member 2 · Custody & Protection (242709)`: case list/selector, custody
history table, chain valid/broken label with re-check button, last
checkpoint time/result, checkpoint history, protection table and
Status / Protect / Unprotect buttons, "Start services" button and service state.

## xv6 contribution

* `xv6/protect.c` — `protect(path)` adds the inode number to a
  spinlock-protected kernel table.
* `xv6/sysfile.c` — `sys_write`, `sys_open` with `O_TRUNC`, and `sys_unlink`
  return `-1` for protected inodes.
* `xv6/ptest.c` — test program printing `ptest: PASS`;
  `patches/member2.patch` contains only this syscall.

## Tests

```sh
make test          # custodyd FIFO/SIGUSR1/checkpoints, SIGTERM+final checkpoint, tamper chain_check, protection unsupported
make xv6-test      # ptest
```

Last run: all integration sections passed (`custodyd SIGTERM during journal
writes` produced a valid final checkpoint and valid chain after restart;
tampered DB copy reported `CHAIN|broken|2|...`; `protect_ctl unsupported`
exits 1); `ptest: PASS` in QEMU.

## Commit ownership

Member 2 must commit `module2-242709/` (and their xv6/kernel-patch pieces)
from their own GitHub account; see `handoffs/member-2-abdul-hannan.md`.
