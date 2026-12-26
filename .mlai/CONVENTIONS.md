<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Conventions

## Guards (added after a mistake repeated)
- Before finishing, stop the servers and background commands you started; long-lived work goes in a job or the preview.
- Report a test, build or fix as passing only after running it in the same task; quote the command and its result, and write "Not verified:" otherwise.
- A build, test or check run must not delete anything: each run gets a fresh directory under `.scratch/`, never a reused `build/` or a `clean` target.

## Before pushing
- `Tools/ci/check-format.sh`, `Tools/ci/check-spdx.sh`, `Tools/ci/check-layout.sh` and `Tools/ci/check-commit-subjects.sh origin/main..HEAD` must all pass. `Tests/gates/planted.sh` proves the gates still catch what they claim.
- Commit subjects: a lowercase scope and a colon, then the change, at most 72 characters. The author line is the owner in `Tools/ci/commit-owner`.
- `main` is the integration branch. Work happens on one `wp/...` branch and one pull request per reviewable step, merged by fast-forward once every CI check is green, so the owner stays the committer. Never force-push `main`; if CI is red, find the cause and fix it. Commits use only the owner's git identity as author and committer, with no co-author, session or generated-by lines.

## Layout
- `Docs/design/SYSTEM-DESIGN.md` §3.2 is the only tree of record. `Tools/ci/layout.txt` is the machine copy of it; `check-layout.sh` fails on an undeclared directory, a component without a manifest, or any drift between the two. A new directory is added to both in the same commit.
- There is no `Legacy/`: the old desktop tree was removed and is readable only in history at `5112c72bc`.

## libcc_kext
- Every module is proved by its own host suite under `Tests/host/libcc_kext_<module>/` (`run.sh` + `test.toml` + `check.c`, expected values from the standard, never from this implementation). Do not report a module done without its suite passing.
- Make the final message self-contained: what changed, how it was checked and what is open; do not point to earlier messages.
- Do not weaken assertions to make tests pass.
