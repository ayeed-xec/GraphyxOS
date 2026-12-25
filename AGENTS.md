<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Agent instructions for GRAPHYX

## Build and check commands are non-destructive
- A build, test or check command must not delete or overwrite existing files: no
  `rm`, no `rm -rf`, no `clean` target or `clean` step, and no `>` redirect onto a
  file that already exists.
- Build into a new folder under `.scratch/` for each run (`.scratch/<what>/<run>`),
  and point the toolchain there (`BUILD_DIR`, `--root`, `cargo --target-dir`)
  instead of reusing `build/` or `Tools/forge/target/` from an earlier run.
- A repeated run needs a fresh path, not a cleanup: use a new run directory rather
  than removing the previous one.
- When cleanup is genuinely needed (a generated tree that would otherwise mask a
  failure), collect it into one command at the end of the run and say what it removed.
- `build/` and `Tools/forge/target/` are generated and untracked; a `docker run -v
  "$PWD:/src"` gate leaves root-owned files there, which makes the next host build
  fail with `Operation not permitted`. Fix the ownership (`chown`) instead of
  deleting the tree.

## Background commands
- Before finishing, stop the servers and background commands you started; long-lived work goes in a job or the preview.

## Reporting
- Report a test, build or fix as passing only after running it in the same task, and
  quote the command with its real exit status. Otherwise write "Not verified:".
