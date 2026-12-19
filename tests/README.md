# Tests

All tests run from the repository root on Linux (or WSL) after building.

```sh
make bins test-bins experiment-bins   # build binaries used by tests
make test                             # all userspace suites below
make xv6-test                         # xv6 QEMU tests (auto-builds xv6)
```

## Files

| Path | What it tests |
| :--- | :--- |
| `hash_test.c` | SHA-256 and BLAKE2b-256 known-answer vectors (built as `build/hash_test`) |
| `run_tests.sh` | End-to-end integration suite: layout/ignore/patch checks, init, acquisition A/B, identity/metadata, `verify_worker`, `custodyd` FIFO/SIGUSR1/checkpoints, verification service+CLI, dashboard API security, tamper detection, `custodyd` SIGTERM+final checkpoint, SIGINT acquisition `.partial`, worker SIGTERM `.partial`, interrupted verification operational failure, reports, protection refusal, status/custody JSON |
| `test_source_identity.sh` | Canonical source path, symlink/hard-link destination collisions, relative paths, unsupported source types, direct worker same-file refusal |
| `run_xv6_tests.sh` | Builds `xv6/` if needed and runs the QEMU checks below |
| `xv6_qemu.py` | QEMU `-nographic` expect driver (stdlib only) used by the runner |
| `experiment.py` | Compatibility wrapper that executes `graphs/experiment.py` |
| `../module1-242757/tests/test_report.py` | 8 report/chain/escaping tests (unittest) |
| `../module1-242757/tests/test_server.py` | 5 dashboard security/binding tests (unittest) |

## Requirements

* `gcc`, `make`, `libsqlite3-dev`, `bash`, `python3` (stdlib: `sqlite3`,
  `hashlib`, `json`, `http.server`, `socket`, `urllib`), `sha256sum`,
  `truncate`, `realpath`, `cmp`.
* xv6 tests: `qemu-system-i386` (`qemu-system-x86`), `gcc-multilib` (for
  `-m32`), `make`.
* No test writes to a real block device or uses the network beyond loopback
  `127.0.0.1`.

## xv6 QEMU checks

```text
vcheck README  -> vcheck: PASS
vcheck cat     -> vcheck: PASS
ptest          -> ptest: PASS
acqstat        -> acqstat: PASS
```

Useful environment variables:

* `ALETHEIA_FORCE_XV6_BUILD=1` — rebuild `xv6/` from scratch before testing.
* `ALETHEIA_SKIP_XV6_BUILD=1` — use existing `xv6/xv6.img` and `xv6/fs.img`.
* If QEMU or gcc is unavailable, `run_xv6_tests.sh` prints a skip message and
  exits 0.

## Last verified result

On the development machine (Ubuntu 24.04 on WSL2, gcc 13.3, Python 3.12):

* `tests/run_tests.sh` → `ALL TESTS PASSED`
* `python3 -m unittest discover -s module1-242757/tests -p 'test_*.py' -v` → 13 tests OK
* `tests/test_source_identity.sh` → `SOURCE IDENTITY TESTS PASSED`
* `tests/run_xv6_tests.sh` → `ALL XV6 TESTS PASSED`

See `docs/test-cases.md` for the requirement-to-test table and manual checks
(protection matrix on a patched kernel, interactive GUI/dashboard).
