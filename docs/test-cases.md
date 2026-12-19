# Test cases and verification record

The test suite is automated and requires no real block device or network:
`make test` runs the shell integration suite, the Member 1 Python unit tests
and the Member 3 source-identity suite; `make xv6-test` boots the add-on
kernel in QEMU. The tests use temporary directories and clean up background
processes on exit.

## Required key test cases

| # | Specification case | Expected | Automated coverage | Status |
| ---: | :--- | :--- | :--- | :--- |
| 1 | Verify unchanged image | MATCH / `verified` + audit event `EVIDENCE_VERIFIED` | `tests/run_tests.sh` → `verification service and CLI` (EV-A/EV-B verified, two `EVIDENCE_VERIFIED` rows); `verify_worker` standalone test compares SHA-256 and BLAKE2b-256 with Python `hashlib` for algorithms A and B | Passed |
| 2 | Truncate then verify | MISMATCH / not accepted, `VERIFICATION_MISMATCH`, exit 1 | `tests/run_tests.sh` → `tamper detection` truncates EV-A to 3 MiB, runs `aletheia verify`, asserts exit 1, `status=mismatch`, stored `verified_sha256` equals actual truncated-image SHA-256, event `VERIFICATION_MISMATCH` | Passed |
| 3 | Write attempts on protected block device | Every write rejected (write, dd, mkfs, discard) while `aletheia_protected=1` | `extra-feature/experiment/protection_test.sh` (8-cell matrix; produces `graphs/protection_experiment.csv`), `bypass_test.sh` (12 indirect routes) and `extra-feature/vm/workflow_test.sh`, run on the patched kernel by `make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage` | Passed in QEMU; log in `extra-feature/results/extra-feature-test.log` |
| 4 | SIGTERM to `custodyd` during journal write | Queue drained, final checkpoint written, chain valid after restart | `tests/run_tests.sh` → `custodyd SIGTERM during journal writes`: sends 25-event burst, SIGTERMs daemon, asserts final checkpoint equals total entry count with result `valid`, restarts daemon and `aletheia custody-check` still exits 0 | Passed |
| 5 | Acquire to valid destination | Image created byte-identical; canonical source identity and metadata recorded | `tests/run_tests.sh` → `acquisition (algorithms A and B)`: compares images with `cmp`, checks `source_identity`, size, status, digest, protection field, `progress.json` | Passed |
| 6 | Ctrl+C during acquisition | `*.partial` kept, never a complete image, exit 2, `status=partial`, `ACQUISITION_PARTIAL` | `tests/run_tests.sh` → `interrupted acquisition (SIGINT -> .partial)` (256 MiB sparse file, SIGINT to CLI while running, asserts no final `.raw`, `.partial` exists, DB status partial, event recorded) and direct `acq_worker` SIGTERM test | Passed |

The full suite also covers additional cases beyond the key list (signals,
IPC, dashboard security, reports, protection refusal, xv6 syscalls).

## `tests/run_tests.sh` sections

| Section | What is asserted |
| :--- | :--- |
| `hashes` | `hash_test` checks SHA-256 and BLAKE2b-256 against known vectors |
| `repository layout` | Required layout paths exist; `.gitignore` contains `build/`, `*.o`, `*.d`, `*.img`, `*.sym`, `*.asm`, `fs.img`, `xv6.img`, `*.pro.user`, `moc_*`, `ui_*`; `patches/combined.patch` reverse-applies cleanly to the integrated `xv6/` tree |
| `case init` | `case.db` and both FIFOs created; conflicting case ID rejected with a clear message and does not add a second case |
| `acquisition (algorithms A and B)` | Both algorithms produce identical images with correct SHA-256; canonical source path; metadata, protection field, identity and `progress.json` correct |
| `verify_worker standalone (algorithms A and B)` | Worker `RESULT|OK` SHA-256 and BLAKE2b-256 match Python `hashlib` for both algorithms |
| `custody daemon: FIFO, SIGUSR1, checkpoints` | `custodyd` starts, an `EVENT|...` line on `custody.fifo` is journaled, SIGUSR1 logs journal entry count/tail |
| `verification service and CLI` | `aletheia-verify` handles requests on `evidence.fifo`, forks `verify_worker`, writes `EVIDENCE_VERIFIED`; CLI reports `verified` with expected/actual/BLAKE2b digests |
| `dashboard API` | GET `/api/cases`, `/api/case`, `/api/report` (JSON download and HTML), `/`; 404 for missing/traversal cases; POST without `X-Aletheia` → 403; POST with header runs `custody-check`; `X-Content-Type-Options: nosniff` |
| `tamper detection` | Truncated image → mismatch (case 2); modified copy of journal → `chain_check` exits 1 with `CHAIN|broken|2|...` |
| `verify service SIGTERM: operational failure, not tamper` | Service exits cleanly when terminated |
| `custodyd SIGTERM during journal writes` | Case 4: final checkpoint and chain validity after restart |
| `interrupted acquisition (SIGINT -> .partial)` | Case 6 for CLI and direct worker |
| `interrupted verification recorded as operational failure` | SIGTERM to `aletheia-verify` while hashing a slow image: CLI exits 2, `status=failed`, `verified_sha256` empty, event `VERIFICATION_FAILED` with `operational failure`, zero `VERIFICATION_MISMATCH` rows, chain remains valid |
| `reports` | JSON and HTML reports contain `tool: ALETHEIA OS`, valid chain with algorithm B, per-evidence statuses (mismatch/verified/partial), summary counts, last checkpoint, timeline, protection table, HTML escaping |
| `protection interface (unpatched kernel)` | `protect_ctl` reports `unsupported` and exits 1 without the kernel patch; `aletheia acquire` refuses an unprotected block device before opening it and creates no image (uses a loop/block device if present; skips if none) |
| `status / custody-check JSON` | `aletheia status --json` and `aletheia custody-check --json` agree with SQLite counts and chain algorithm |

## Member 1 Python unit tests (`module1-242757/tests/`)

13 tests, run via `python3 -m unittest discover -s module1-242757/tests -p 'test_*.py' -v`:

* `test_report.py` (8): valid SHA-256 chain, valid BLAKE2b-256 chain, wrong
  algorithm rejected, changed detail breaks chain, missing link breaks chain,
  HTML escaping of user text, report shows broken chain and algorithm,
  `build_report()` reads a real case database.
* `test_server.py` (5): dashboard binds only to loopback, external `--bind`
  rejected, case list/resolution, unknown or traversal case rejected, POST
  guard requires `X-Aletheia` and local `Host`.

## Member 3 source identity tests (`tests/test_source_identity.sh`)

Covers canonical source path recording (including relative paths through a
symlinked directory), destination-is-symlink-to-source refusal, source-symlink
to existing destination refusal, hard-link collision refusal, direct
`acq_worker` same-file refusal, symlinked evidence directory collision,
unsupported source types (directory, FIFO), and chain validity afterwards.
The script never touches a real block device.

## xv6 tests (`tests/run_xv6_tests.sh` + `tests/xv6_qemu.py`)

Boots the built `xv6.img` with `qemu-system-i386 -nographic` and runs:

| Command | Expected output |
| :--- | :--- |
| `vcheck README` | `vcheck: PASS` |
| `vcheck cat` | `vcheck: PASS` |
| `ptest` | `ptest: PASS` |
| `acqstat` | `acqstat: PASS` |

The runner builds `xv6/` (`make` + `make fs.img`) if `xv6.img` or `fs.img` is
missing, and exits 0 with a skip message if QEMU or gcc is unavailable.
Requires `gcc-multilib` for the 32-bit xv6 build.

## Manual and patched-kernel checks

1. **Protection matrix (case 3):** needs the patched kernel, which boots in
   QEMU (see `extra-feature/README.md`):

   ```sh
   make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage
   ```

   Passed on 19 December 2026: unprotected column all `permitted`, protected
   column all `blocked` with `EROFS` and the raw data unchanged.

2. **GUI smoke test:** `make gui && QT_QPA_PLATFORM=offscreen
   ./build/aletheia-gui --selftest` → `ALETHEIA-GUI-SELFTEST OK`.
   Interactive check: open a case with evidence, confirm the three member
   tabs show overview/match-mismatch/timeline/report download (Member 1),
   custody history/chain/checkpoint/protection (Member 2), and source
   identity/destination/progress/status (Member 3).

3. **Live dashboard check:** `build/aletheia dashboard --cases-root cases
   --port 8484`, open `http://127.0.0.1:8484`, verify the evidence table,
   timeline, protection panel and report download.

4. **Block-device acquisition:** part of `make vm-test`. An unprotected disk is
   refused; after `aletheia protect ... on` it is acquired, the image is
   identical, and the serial number and protection state are recorded.

## Last verified run

On the development machine (Ubuntu 24.04 / WSL2, gcc 13.3, Python 3.12):

* `make bins test-bins` — clean build.
* `python3 -m unittest discover -s module1-242757/tests ...` — 13 tests OK.
* `tests/run_tests.sh` — `ALL TESTS PASSED`.
* `tests/test_source_identity.sh` — `SOURCE IDENTITY TESTS PASSED`.
* `tests/run_xv6_tests.sh` — `ALL XV6 TESTS PASSED` (`vcheck README`,
  `vcheck cat`, `ptest`, `acqstat`).
* `make gui` + `QT_QPA_PLATFORM=offscreen build/aletheia-gui --selftest` —
  `ALETHEIA-GUI-SELFTEST OK`.
* `make experiments` — real CSVs and PNGs written (see `graphs/README.md`).
