# Submission checklist

What is already done in this repository vs what still requires the team,
the GitHub accounts, or the target Debian 13 / patched-kernel machine.

## A. Done in this working tree

* All three modules implemented and built with the root `Makefile`.
* Shared Qt 6 app in `app/aletheia.pro`; headless selftest passes.
* Local-only web dashboard and offline HTML/JSON report generator.
* `xv6/` = pristine `mit-pdos/xv6-public` + `fcrc`, `protect`, `diskreads`
  and tests (`vcheck`, `ptest`, `acqstat`); QEMU tests pass.
* `patches/member1.patch`, `member2.patch`, `member3.patch`,
  `combined.patch`; apply checks pass.
* `extra-feature/` kernel patch (Linux 6.12), `protect_ctl` integration,
  protection experiment scripts, Debian 13 live-build scripts.
* Real M6 experiment data/plots in `graphs/`.
* Final report PDF in `report/ALETHEIA-OS-Report.pdf`.
* Automated tests pass: `make test`, `make xv6-test`; GUI selftest OK.
* Documentation: `README.md`, `docs/*`, module READMEs, `handoffs/*`.

## B. Team actions still required

1. **Member 1 (Abdul Sami Umer, 242757)** configures git with their own
   GitHub identity and commits their module folder from their own account.
   See `handoffs/member-1-abdul-sami.md` for commands and file list.

2. **Member 2 (Abdul Hannan Muzaffar, 242709)** does the same for their
   module folder and protection patch. See
   `handoffs/member-2-abdul-hannan.md`.

3. **Group number and repository name.** The required name is
   `CS325L-A-<group no>-ALETHEIA`. Determine the group number, rename the
   GitHub repository (Settings → Rename) and optionally the local folder.
   Update the remote URL if the repo is renamed:

   ```sh
   git remote set-url origin https://github.com/<owner>/CS325L-A-<Gxx>-ALETHEIA.git
   ```

   No repository rename/push has been done here.

4. **Push commits** (normal push, never force-push / rewrite history):

   ```sh
   git push origin main
   ```

5. **Confirm GitHub contributors** show commits from all three accounts for
   their module folders. Existing older commits by Abdul Hannan predate the
   split; Members 1 and 2 must add their own new commits.

6. **Final checks before tagging**:

   ```sh
   make test
   make xv6-test
   make gui && QT_QPA_PLATFORM=offscreen ./build/aletheia-gui --selftest
   git status --short          # should be clean except ignored outputs
   ```

7. **Tag the final submission commit and push the tag**:

   ```sh
   git tag -a final-submission -m "ALETHEIA OS final submission"
   git push origin final-submission
   ```

8. **Create the submission zip including `.git`** (exclude build outputs):

   ```sh
   # from the parent directory of the repo
   zip -r CS325L-A-<Gxx>-ALETHEIA.zip CS325L-A-<Gxx>-ALETHEIA \
       -x '*/build/*' -x '*/xv6/*.o' -x '*/xv6/*.d' -x '*/xv6/*.img' \
       -x '*/xv6/*.asm' -x '*/xv6/*.sym' -x '*/xv6/_*' -x '*/xv6/kernel' \
       -x '*/xv6/bootblock' -x '*/xv6/entryother' -x '*/xv6/initcode' \
       -x '*/__pycache__/*' -x '*.pyc' -x '*/app/Makefile' \
       -x '*/app/.qmake.stash'
   ```

   `.git/` must be inside the zip (course rule); build artifacts should not.

9. **Submit** the final commit hash (`git rev-parse HEAD` / tag
   `final-submission`), the repository link, and
   `report/ALETHEIA-OS-Report.pdf`.

## C. Validations on the patched kernel

Done on 19 December 2026 in QEMU/KVM (logs in `extra-feature/results/`):

1. The patched kernel builds and boots; the protection matrix, the bypass tests
   and the block-device workflow pass. Repeat with
   `make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage`.

   The live ISO was built with `build-live.sh` and passed `test-live.sh`. It is
   not in the repository (see `.gitignore`); show it in the demo.

Still worth doing before the demo:

2. **Try it on a spare physical disk or USB stick** that holds nothing
   important. Never point a test at real evidence.

3. **Have each member run the tests** on their own computer, so that everyone
   can explain them.

4. **Interactive GUI check** on a desktop: open a case, confirm the three
   tabs (Member 1 overview/match-mismatch/timeline/report download; Member 2
   case list/custody history/chain/checkpoint/protection toggle; Member 3
   source identity/destination/progress/status) and the dashboard in a
   browser.

## D. Notes on honesty of claims

* The kernel was tested in virtual machines, not on physical evidence disks;
  say so if asked.
* Do not fabricate commits for Members 1 and 2 or back-date commits; the
  course checks GitHub contributor history.
* Software write protection is not a hardware write blocker; state this in
  the report/demo if asked.
