# Handoff notes for the team

ALETHEIA OS is implemented and tested in this working tree. The integration
commits were made by Muhammad Ahmed (Member 3, 242727) because that is the
only identity available in this environment; no other member's author
identity or commit date was fabricated.

Course rules still require:

* Each member commits their own module folder **from their own GitHub
  account** in small logical commits over the project weeks.
* No force-push, history rewrite, repository deletion, or fake author/date.
* Tag the final commit `final-submission`; the submission zip must contain
  `.git/`; submit hash + repo link + `report/ALETHEIA-OS-Report.pdf`.

## What each member still needs to do under their own account

| Member | Folder/files to own in their commits | Handoff file |
| :--- | :--- | :--- |
| Abdul Sami Umer (242757) | `module1-242757/` (verification service/worker, report, dashboard, tests), `app/verificationtab.*` | [`member-1-abdul-sami.md`](member-1-abdul-sami.md) |
| Abdul Hannan Muzaffar (242709) | `module2-242709/` (db, custodyd, chain_check, protect_ctl), `app/custodytab.*`, `extra-feature/kernel/`, `xv6/protect.c`, `xv6/ptest.c` | [`member-2-abdul-hannan.md`](member-2-abdul-hannan.md) |
| Muhammad Ahmed (242727) | `module3-242727/`, `app/acquisitiontab.*`, `graphs/`, `xv6/diskreads.c`, `xv6/acqstat.c` | done by integration commits; live-kernel artifacts can be added after target validation |

Because the integration commits already include the implementations,
Members 1 and 2 should make **meaningful follow-up commits** in their module
folders from their accounts: review their code, add or extend tests, run the
tests on their own machine, record validation notes/screenshots, and refine
their module README. Suggested steps are in the per-member files. Do not
create empty/no-op commits or change author dates.

## Shared infrastructure already integrated

* `common/` shared helpers/protocol/hashes, `Makefile`, `.gitignore`,
  `.github/workflows/ci.yml`.
* `app/` shared Qt 6 application (`aletheia.pro`) with the three tabs.
* `xv6/` pristine `mit-pdos/xv6-public` + add-on; `patches/` all four patches.
* `tests/` integration/identity/xv6 runners; `graphs/` real experiment data;
  `report/ALETHEIA-OS-Report.pdf`; `docs/` architecture, protocol,
  experiments, test cases, compliance, submission checklist.

See `docs/submission-checklist.md` for the final team sequence (group number,
repo rename, push, tag, zip, submission).
