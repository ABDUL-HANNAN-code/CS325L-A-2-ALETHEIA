# Handoff — Abdul Sami Umer (242757, Member 1)

## Your module

| Area | Files |
| :--- | :--- |
| Verification worker | `module1-242757/src/verify_worker.c` |
| Verification service | `module1-242757/src/aletheia_verify.c` |
| Report generator | `module1-242757/report/report.py` |
| Web dashboard | `module1-242757/dashboard/server.py`, `dashboard/static/*` |
| Unit tests | `module1-242757/tests/test_report.py`, `test_server.py` |
| GUI verification tab | `app/verificationtab.cpp/.h` (shared Qt app) |
| xv6 syscall | `xv6/fcrc.c`, `xv6/vcheck.c` (patch: `patches/member1.patch`) |

Implemented requirements: forked/exec'd `verify_worker` per image (`waitpid`),
pipe P2 result, SHA-256 + BLAKE2b-256 in two 512 KiB-stack threads joined with
`sem_done` + result mutex, algorithm A sequential vs B parallel, SIGTERM/SIGINT
to the service → operational failure (`status=failed`, `VERIFICATION_FAILED`,
never tamper), SIGPIPE ignored, evidence request consumption from
`evidence.fifo`, audit events on `custody.fifo`, HTML/JSON reports, local-only
CSRF-hardened dashboard, protection state in report/dashboard/timeline.

## What to do from your account

1. Configure git with **your own** name/email (do not use Muhammad Ahmed's
   identity and do not change dates):

   ```sh
   git config user.name "Abdul Sami Umer"
   git config user.email "<your GitHub email>"
   git pull            # after the integrator pushes the integration commits
   ```

2. Verify the build and your tests:

   ```sh
   make bins test-bins
   python3 -m unittest discover -s module1-242757/tests -p 'test_*.py' -v
   bash tests/run_tests.sh
   ```

3. Review `module1-242757/` and make small, meaningful commits under your
   account, for example:
   * add a test for a verification edge case you care about (e.g. missing
     image → `VERIFICATION_FAILED`, `--once` mode) in `module1-242757/tests/`;
   * document your local test run and any fixes in
     `module1-242757/README.md`;
   * commit the GUI verification tab files you reviewed/changed
     (`app/verificationtab.cpp`, `app/verificationtab.h`) — touch only your
     tab, not other members' files.

   ```sh
   git add module1-242757 app/verificationtab.cpp app/verificationtab.h
   git commit -m "module1: add verification edge-case tests and review notes"
   git push origin main
   ```

   (Use normal `git push`; never force-push or rewrite history. If you split
   work over several days, make several real commits then.)

4. Optional: run `build/aletheia dashboard` and `build/aletheia-gui` on your
   desktop and attach a screenshot or notes to your module README/commit if
   your instructor expects demo evidence.

5. If you change anything in `common/` or shared files, coordinate with the
   other members first because all modules depend on them.

## Checks already passing here

* 13 Python unit tests in `module1-242757/tests/` pass.
* Integration sections for verification service/CLI, mismatch detection,
  interrupted verification, reports and dashboard API pass.
* xv6 QEMU: `vcheck README` and `vcheck cat` print `vcheck: PASS`.
* GUI `--selftest` prints `ALETHEIA-GUI-SELFTEST OK`.

Questions to confirm with the group: final group number for the repo name
`CS325L-A-<Gxx>-ALETHEIA`, and tag `final-submission` after all members commit.
