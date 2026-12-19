# Contributors and commit ownership

This project is a three-member OS Lab semester project. The module folders
are distributed as required by the specification:

| Member | Registration | GitHub account (expected) | Module | Main files |
| :--- | :--- | :--- | :--- | :--- |
| Abdul Sami Umer | 242757 | Member 1's own account | Verification, reports, dashboard | `module1-242757/`, `app/verificationtab.*`, xv6 `fcrc.c`/`vcheck.c` |
| Abdul Hannan Muzaffar | 242709 | Member 2's own account | Chain of custody and case service | `module2-242709/`, `app/custodytab.*`, xv6 `protect.c`/`ptest.c`, `extra-feature/kernel/` |
| Muhammad Ahmed | 242727 | Muhammad Ahmed `<muhammad654321123456@gmail.com>` | Evidence acquisition | `module3-242727/`, `app/acquisitiontab.*`, xv6 `diskreads.c`/`acqstat.c`, `graphs/` |

## Authorship rules (course requirement)

* Each member must commit their own module folder **from their own GitHub
  account** so the GitHub contributors graph reflects the split.
* Do not fabricate another member's author name/email or back-date commits.
* Commit in small logical steps across Week 9–14; do not force-push, rewrite
  history, or delete the repository.
* Tag the final submission commit `final-submission` and submit the zip
  (which must include `.git`).

## Current history state

All three members have commits for their own module folder. The shared `xv6/`
changes were committed together by Muhammad Ahmed; each member's part is in
`patches/member1.patch`, `member2.patch` and `member3.patch`.
