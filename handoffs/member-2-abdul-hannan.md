# Handoff — Abdul Hannan Muzaffar (242709, Member 2)

## Your module

| Area | Files |
| :--- | :--- |
| Case database | `module2-242709/src/db.c`, `db.h` |
| Custody daemon | `module2-242709/src/custodyd.c` |
| Chain checker | `module2-242709/src/chain_check.c` |
| Protection control | `module2-242709/tools/protect_ctl.c` |
| GUI custody/protection tab | `app/custodytab.cpp/.h` (shared Qt app) |
| xv6 syscall | `xv6/protect.c`, `xv6/ptest.c`, hooks in `xv6/sysfile.c`/`fs.c` (patch: `patches/member2.patch`) |
| Kernel protection patch | `extra-feature/kernel/aletheia-protect.patch`, `extra-feature/live-build/`, `extra-feature/experiment/` |

Implemented requirements: SQLite WAL/synchronous=FULL schema
(`cases`, `evidence`, `custody`, `checkpoints`, `protection`); `custody.fifo`
events from `aletheia`/`aletheia-verify`/`protect_ctl`; listener thread +
detached 256 KiB checkpoint thread; `chain_check` fork/exec + waitpid with
pipe P3; `sem_pending`/`sem_qspace` + queue/database mutexes; SIGTERM drains
queue and writes final checkpoint; SIGUSR1 logs journal tail/entries; SIGPIPE
ignored; SHA-256 (A) vs BLAKE2b-256 (B) chain links; `protect_ctl` sysfs
`/sys/block/<disk>/aletheia_protected` + DB + audit events; Linux 6.12
block-layer patch.

## What to do from your account

1. Configure git with **your own** name/email (do not use Muhammad Ahmed's
   identity and do not change dates):

   ```sh
   git config user.name "Abdul Hannan Muzaffar"
   git config user.email "<your GitHub email>"
   git pull            # after the integrator pushes the integration commits
   ```

2. Verify the build and tests:

   ```sh
   make bins test-bins
   bash tests/run_tests.sh
   make xv6-test
   ```

3. Review `module2-242709/`, the kernel patch and protection pieces; make
   small meaningful commits from your account, for example:
   * add dedicated tests for `chain_check` / DB behaviour in
     `module2-242709/tests/` (e.g. empty journal, broken link at first
     entry, BLAKE2b vs SHA-256 mismatch);
   * document your local test run or live-kernel results in
     `module2-242709/README.md` / `extra-feature/README.md`;
   * commit the GUI custody/protection tab files you reviewed/changed
     (`app/custodytab.cpp`, `app/custodytab.h`) — touch only your tab.

   ```sh
   git add module2-242709 app/custodytab.cpp app/custodytab.h
   git commit -m "module2: add chain edge-case tests and review notes"
   git push origin main
   ```

   (Normal push only; never force-push or rewrite history.)

4. **Review the extra feature and the 19 December fixes.** The patched kernel
   has been built and booted in QEMU, and the experiment has been measured.
   Muhammad Ahmed's working copy also changes your files: `custodyd.c` (no event
   lost at SIGTERM, one daemon per case), `db.c` (reference BLAKE2b digest kept),
   `app/custodytab.*` and the kernel patch. Read these changes, run them
   yourself, and be ready to explain them in the viva:

   ```sh
   bash extra-feature/vm/build-kernel.sh linux-6.12
   make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage
   ```

   Commit what you have reviewed from your own account.

5. If you change `common/`, `xv6/` shared files or `Makefile`, coordinate
   with the other members first.

## Checks already passing here

* `custodyd` FIFO event round-trip, SIGUSR1, checkpoints pass.
* SIGTERM mid-journal-write produced a final valid checkpoint (entries match
  total count) and chain stayed valid after daemon restart.
* Tampered DB copy → `CHAIN|broken|2|...` exit 1.
* `protect_ctl` reports `unsupported` (exit 1) on this unpatched kernel; an
  unprotected block device is refused by acquisition before opening.
* xv6 QEMU: `ptest` prints `ptest: PASS`.
* `patches/member2.patch` applied to pristine xv6 and passed QEMU earlier.

Questions to confirm with the group: final group number for the repo name
`CS325L-A-<Gxx>-ALETHEIA`, and tag `final-submission` after all members commit.
