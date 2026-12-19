# ALETHEIA OS

**A compact Linux forensic workstation for evidence acquisition, hash-linked
chain of custody, verification and session-scoped evidence protection.**

ALETHEIA OS is the OS Lab semester project: a working userspace suite
(C11 services + Qt 6 GUI + local web dashboard) plus a shared xv6 teaching
kernel add-on and a Linux 6.12 block-layer protection patch for the
Debian 13 live-system target.

Every requirement from the project specification is mapped in
[`docs/spec-compliance.md`](docs/spec-compliance.md); the submission steps
still owned by the team are listed in
[`docs/submission-checklist.md`](docs/submission-checklist.md).

---

## What is implemented

| Area | Implementation |
| :--- | :--- |
| **M1 processes** | `aletheia-verify` forks/execs `verify_worker` per image (`waitpid`); `custodyd` forks/execs `chain_check` per checkpoint (`waitpid`); `aletheia` CLI forks/execs `acq_worker` per source (`waitpid`, P1 pipe) |
| **M2 IPC** | Pipe P2 `verify_worker → aletheia-verify`; FIFO `runtime/evidence.fifo` (`aletheia → aletheia-verify`, line `EVIDENCE\|…\|…\|…\|…\|…\|status`); FIFO `runtime/custody.fifo` (`aletheia`, `aletheia-verify`, `protect_ctl` → `custodyd`); Pipe P3 `chain_check → custodyd` |
| **M3 signals** | SIGINT/SIGTERM forwarding and P1 forwarding to the worker; verify-service interruption records **operational failure** (`status=failed`, `VERIFICATION_FAILED`, never tamper); `custodyd` SIGTERM journals every event already sent and writes a final checkpoint; SIGINT to `aletheia-gui` stops the services it started, in order; SIGUSR1 logs journal tail/entries; SIGPIPE ignored; SIGCHLD reaping; worker SIGINT/SIGTERM renames incomplete output to `.partial` |
| **M4 threads** | `verify_worker`: two 512 KiB-stack threads (SHA-256 and BLAKE2b-256); `custodyd`: listener thread + detached checkpoint thread (256 KiB stack); `acq_worker`: reader thread (1 MiB stack) + writer thread |
| **M5 synchronisation** | `verify_worker`: `sem_done` + result mutex; `custodyd`: queue semaphores (`sem_pending`, `sem_qspace`) + queue/journal mutexes; `acq_worker`: ring buffer `sem_empty`/`sem_full` + ring mutex |
| **M6 algorithms** | Verification **A** sequential single-thread vs **B** parallel two-thread; chain link **A** SHA-256 vs **B** BLAKE2b-256; acquisition **A** single-thread loop vs **B** reader/writer ring buffer. Measured charts + raw CSVs in [`graphs/`](graphs/README.md) |
| **M7 GUI** | Qt 6 app `app/` (shared `.pro`) with Member 1 verification/report tab, Member 2 custody/protection tab, Member 3 acquisition tab; plus local-only web dashboard |
| **xv6 syscalls** | `fcrc(path, &crc)` (kernel CRC32 via `readi`/`copyout`, test `vcheck`), `protect(path)` (inode table; write/open-trunc/unlink refused, test `ptest`), `diskreads()` (cache-miss counter in `bread()`, test `acqstat`) in `xv6/` + patches in `patches/` |
| **Extra feature** | Session-scoped block-device write protection: Linux 6.12 patch `extra-feature/kernel/aletheia-protect.patch` (`/sys/block/<disk>/aletheia_protected`), `protect_ctl`, GUI/web Protect/Unprotect, acquisition refuses unprotected block sources (fails closed), write-attempt experiment |
| **Persistence** | SQLite case database (`cases` , `evidence`, `custody`, `checkpoints`, `protection`) in WAL mode, `synchronous=FULL` |
| **Reporting** | HTML/JSON report generator and a local-only dashboard (loopback bind, CSRF header, Host/Origin check) |

Naming note: the project files, binaries, FIFOs, sysfs attribute and database
environment variables all use the **ALETHEIA** name (`aletheia`,
`aletheia-verify`, `custodyd`, `verify_worker`, `chain_check`, `acq_worker`,
`protect_ctl`, `aletheia-gui`, `evidence.fifo`, `custody.fifo`,
`aletheia_protected`).

---

## Repository layout

```text
README.md                 this file
Makefile                  build, test, experiments, xv6-test targets
app/                      shared Qt 6 main window + three member tabs (aletheia.pro)
common/                   shared C library: util, FIFO protocol, SHA-256, BLAKE2b-256
module1-242757/           verification service, worker, report generator, dashboard, tests
module2-242709/           SQLite case DB, custodyd, chain_check, protect_ctl
module3-242727/           aletheia CLI, acq_worker, source identity/destination checks
extra-feature/            Linux 6.12 protection patch, experiment, live-build scripts
xv6/                      MIT xv6-public teaching kernel + fcrc/protect/diskreads add-on
patches/                  member1.patch, member2.patch, member3.patch, combined.patch
graphs/                   real M6 experiment CSVs, environment.txt, PNG charts, harness
report/                   final report PDF
tests/                    integration shell tests, source-identity tests, xv6 QEMU runner
docs/                     architecture, protocol, experiments, test cases, compliance, checklist
handoffs/                 ownership notes for Members 1 and 2
```

---

## Build and test (Linux / WSL)

Requirements: `gcc`, `make`, `libsqlite3-dev` (plus `libsqlite3` runtime),
`python3`. Optional: `qmake6` / Qt 6 widget dev packages for the GUI,
`qemu-system-x86` + `gcc-multilib` for the xv6 QEMU tests,
`python3-matplotlib` for regenerating experiment plots.

```sh
make                # builds userspace binaries into build/ and the Qt GUI if qmake6 exists
make test           # integration shell suite + Python unit tests + source identity suite
make xv6-test       # builds xv6 and boots QEMU for vcheck, ptest, acqstat
make experiments    # reruns the M6 experiments and regenerates graphs/*.csv|png
```

What the test targets cover:

* `tests/run_tests.sh` — hashes, repository layout/ignore rules, case init,
  acquisition A/B, source identity, standalone `verify_worker`, `custodyd`
  FIFO/SIGUSR1/checkpoints, verification service + CLI, dashboard API
  security, truncation and journal tamper detection, `custodyd` SIGTERM
  with 1,200 events in flight (none may be lost) + final checkpoint, one
  SIGINT stopping the GUI and both services, a restored image verifying again
  after a mismatch, interrupted acquisition (`.partial`),
  interrupted verification recorded as operational failure, reports, the
  protection interface on an unpatched kernel, and status/custody JSON.
* `module1-242757/tests/` — 13 Python unit tests for report chain
  verification/escaping and dashboard binding/CSRF guards.
* `tests/test_source_identity.sh` — canonical source path, symlink and
  hard-link destination collisions, relative paths, unsupported source
  types, worker same-file refusal.
* `tests/run_xv6_tests.sh` — boots the add-on kernel in QEMU and runs
  `vcheck README`, `vcheck cat`, `ptest`, `acqstat`.

The last verified run on the development machine (Ubuntu 24.04 on WSL2):
all suites pass, GUI `--selftest` prints `ALETHEIA-GUI-SELFTEST OK`, and
`make xv6-test` prints `ALL XV6 TESTS PASSED` (see `docs/test-cases.md`).

---

## Quick start

```bash
# 1. Create a case
build/aletheia init cases/CASE-2026-001 \
    --case-id CASE-2026-001 --examiner "A. Examiner"

# 2. Start the custody daemon in the background (optional but recommended)
build/aletheia daemon cases/CASE-2026-001 --interval 30 &

# 3. Acquire a regular-file source (block devices require protection first)
build/aletheia acquire cases/CASE-2026-001 /evidence/source.raw \
    --id EV-001 --label "suspect disk" --algo B

# 4. Verify the stored image
build/aletheia verify cases/CASE-2026-001 EV-001

# 5. Re-verify the hash-linked journal independently
build/aletheia custody-check cases/CASE-2026-001

# 6. Generate a report
build/aletheia report cases/CASE-2026-001 --format html --out report.html

# 7. Open the Qt GUI or the local web dashboard
#    (--start-services also runs custodyd and aletheia-verify; Ctrl+C stops all)
build/aletheia-gui --cases-root cases --start-services
build/aletheia dashboard --cases-root cases --port 8484
# http://127.0.0.1:8484
```

Run the Member 1 verification service in its own terminal (or from the GUI):

```bash
build/aletheia verify-service cases/CASE-2026-001 --algo B
```

`aletheia verify-service` listens on `runtime/evidence.fifo` and verifies
each `EVIDENCE|...` request by forking `verify_worker`, writing back an audit
event on `custody.fifo`, and updating the evidence record.

For a real block device, protect it first (requires a kernel with
`extra-feature/kernel/aletheia-protect.patch` applied):

```bash
sudo build/aletheia protect /dev/sdb on
build/aletheia acquire cases/CASE-2026-001 /dev/sdb --id EV-DISK
sudo build/aletheia protect /dev/sdb off
```

Acquisition refuses an unprotected block device unless
`--allow-unprotected` is given; that flag exists only for tests on scratch
devices. See [`extra-feature/README.md`](extra-feature/README.md) for the
kernel patch, the write-attempt experiment, and the Debian 13 live image
build scripts.

---

## Algorithms at a glance

* **Verification digests:** SHA-256 and BLAKE2b-256. `verify_worker`
  algorithm **A** hashes them sequentially in one thread; algorithm **B**
  hashes both in parallel in two 512 KiB-stack threads and joins on
  `sem_done`.
* **Custody link:** `hash_n = H(prev_hash | ts | actor | event | subject | detail)`
  where `H` is SHA-256 (algorithm A) or BLAKE2b-256 (algorithm B). The case's
  algorithm is stored at `aletheia init --chain-algo A|B` (default A); the
  first link uses 64 zeroes as `prev_hash`. `chain_check` recomputes every
  link and exits 0 (valid), 1 (broken) or 2 (error).
* **Acquisition:** algorithm **A** is one read→write loop; algorithm **B**
  is a reader thread (1 MiB stack) feeding a 4-slot × 1 MiB ring buffer
  consumed by a writer thread using `sem_empty`/`sem_full`.

Measured results (5 repetitions, median, warm cache on tmpfs):

| Experiment | Result |
| :--- | :--- |
| Verification, 128 MiB | A 0.672 s, B 0.479 s → **B 1.40× faster** (1.3–1.4× across 1–128 MiB) |
| Chain check, 50,001 entries | A 87.3 ms, B 65.6 ms → **B 1.33× faster** (fixed SQLite cost dominates ≤1k entries) |
| Acquisition, 128 MiB | A 0.552 s, B 0.501 s → **B 1.10× faster** (copy/disk-bound; ring buffer mainly exercises M4/M5) |

Raw numbers and charts are in `graphs/`; the methodology is in
[`docs/experiments.md`](docs/experiments.md).

---

## xv6 teaching kernel add-on

`xv6/` starts from the unmodified `mit-pdos/xv6-public` tree (commit
`xv6: original source`) and adds the three member syscalls:

| Syscall | Member | Behaviour | Test |
| :--- | :--- | :--- | :--- |
| `int fcrc(char *path, uint *crc)` | Abdul Sami Umer (242757) | Computes IEEE CRC32 of the file inside the kernel with `readi()` and returns it via `copyout()` | `vcheck` |
| `int protect(char *path)` | Abdul Hannan Muzaffar (242709) | Adds the inode to an in-kernel protected table; `write`, `open(O_TRUNC)` and `unlink` on it return `-1` | `ptest` |
| `int diskreads(void)` | Muhammad Ahmed (242727) | Returns the count of `bread()` cache misses accumulated under `bcache.lock` | `acqstat` |

`patches/combined.patch` contains all three syscalls (paths `a/xv6/...`);
`patches/member{1,2,3}.patch` contain each member's part. They were
verified to apply to pristine xv6 and to build/pass the QEMU tests. See
[`patches/README.md`](patches/README.md).

---

## Extra feature: session-scoped evidence write protection

* `extra-feature/kernel/aletheia-protect.patch` adds a per-disk
  `aletheia_protected` flag to Linux 6.12's `struct gendisk` and an RW sysfs
  attribute `/sys/block/<disk>/aletheia_protected`. While it is 1, write opens
  fail with `EROFS` in `bdev_open()`, and `submit_bio_noacct()` fails any other
  write request before a driver sees it. Partitions inherit the flag.
* `protect_ctl` (used by `aletheia protect` and the GUI/web design) writes
  the flag and records the state in the `protection` table and audit journal.
* Member 3 checks protection on block-device sources before acquisition and
  **fails closed** if the attribute is missing or 0 (unprotected), naming
  `--allow-unprotected` only for tests.
* **Built, booted and tested** on 19 December 2026 in QEMU/KVM: write, dd, mkfs
  and discard are permitted on an unprotected device and blocked on a protected
  one, and no indirect route (mounted file system, `mmap`, earlier descriptor,
  journal replay, stacked loop device) wrote a sector. Repeat it with
  `make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage`; see
  [`extra-feature/README.md`](extra-feature/README.md).
* **Live ISO** (Debian 13.8 + our kernel + ALETHEIA) built and boot-tested. It
  protects every disk at boot, before anything is mounted. See
  [`extra-feature/live-build/README.md`](extra-feature/live-build/README.md).

---

## Team and ownership

| Member | Registration | Module folder | Main ownership |
| :--- | :--- | :--- | :--- |
| Abdul Sami Umer | 242757 | `module1-242757/` | Verification service/worker, report generator, dashboard, Qt verification tab, `fcrc` |
| Abdul Hannan Muzaffar | 242709 | `module2-242709/` | SQLite case DB, `custodyd`, `chain_check`, `protect_ctl`, Qt custody tab, `protect`, kernel protection patch |
| Muhammad Ahmed | 242727 | `module3-242727/` | `aletheia` CLI orchestrator, `acq_worker`, source identity, Qt acquisition tab, `diskreads`, experiments |

Shared files (`common/`, `app/`, `xv6/`, `patches/`, `docs/`, `graphs/`,
`Makefile`, `tests/`, `report/`) are integrated from all three modules.
GitHub contributions reflect commits made from each member's own account;
see [`CONTRIBUTORS.md`](CONTRIBUTORS.md) and [`handoffs/`](handoffs/README.md)
for the current commit ownership status.

---

## Honest limitations

* The patched kernel was tested in virtual machines, not yet on a physical
  computer with a real evidence disk.
* Write protection is a software block-layer flag. It is **not** a hardware
  write blocker and does not stop SCSI pass-through commands (`SG_IO`), DMA or
  physical tampering.
* The dashboard is single-examiner, has no login, and binds only to
  `127.0.0.1`; do not expose it to a network.
* Block-device acquisition requires the patched kernel; without the sysfs
  attribute, block sources are refused by design. Regular-file sources work
  without the patch.
* `tests/run_tests.sh` intentionally never writes to a real block device; the
  protection test only checks the refusal path on an unprotected device.
  `make vm-test` covers the rest inside a virtual machine.
* Some pre-existing repository commits in `git log` predate this module
  split and are authored by earlier contributors; new commits are made by
  each member from their own account as required by the course.

## License

GPL-3.0-or-later. See [`LICENSE`](LICENSE). The `xv6/` directory retains its
own MIT-style `LICENSE` and attribution from `mit-pdos/xv6-public`.
