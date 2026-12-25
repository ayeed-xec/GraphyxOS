<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d repo rules: what an implementer must follow so work on `wave-2d-boot` passes CI

Survey date 2026-12-17. Read-only survey of `the repository root`, branch `wave-2d-boot`,
HEAD `34f8afce` = `origin/darwin-clean` (shallow clone, 1 commit). No file in the repo was
edited. Gate runs quoted below wrote only into the session scratchpad.

Legend: **[V]** = verified by reading the cited code/doc (or by a command quoted with its
exit status). **[I]** = inference, not machine-checked or not verifiable here.

State of the tree while surveying: the working tree is dirty and is being edited by other
sessions at the same time (uncommitted: `Docs/DECISIONS.md` (adds ADR-72), `Docs/STATUS.md`,
`Kernel/README.md`, `Kernel/make.sh`, five `Kernel/libcc_kext/include/corecrypto/*.h`,
`Tools/iig/src/*`, `Tools/forge/src/{bootstrap,host,license,main,manifest,ninja,xcrun}.rs`,
`Tests/forge/negative/*`, untracked `Tests/forge/positive-schema/hosttool/`). Line numbers for
those files are as read at survey time and may shift.

---

## 0. The three findings that change how you work

1. **[V] The commit gate rejects this session's required trailers and its git identity.**
   `Tools/ci/check-commit-subjects.sh` fails any message matching (case-insensitive,
   whole body) the tool list at line 49
   (`claude(-code)?|anthropic|openai|...|llms?`) or the `produced` pattern at line 58, whose
   first alternative is `^[[:space:]]*(co-authored|co-developed|assisted|helped|generated)-by:`.
   The check is lines 108-112:
   ```
   message=$(git -C "$ROOT" show -s --format=%B "$sha")
   if hit=$(grep -iE -m1 -- "\b($tools)\b|$produced" <<<"$message"); then
       printf 'error: %s: message says how the change was produced: %s\n' ...
       fail=1
   ```
   I replayed that exact regex against the two trailers: both hit
   (`Co-Authored-By: Claude Fable 5.2 <noreply@anthropic.com>` and
   `Claude-Session: https://claude.ai/code/...`), grep exit 0 = gate failure.
   Lines 101-107 also require author **and** committer to equal the one line of
   `Tools/ci/commit-owner`
   (`Shaikh Ayeed Mohd Ali <225547338+ayeed-xec@users.noreply.github.com>`); this checkout's
   `git config user.name/user.email` is `Claude <noreply@anthropic.com>`, which fails both
   roles. The rule behind the gate is ADR-29 (`Docs/DECISIONS.md:313-318`: "No commit
   carries an AI tool's name, email, co-author trailer or session link ... Agents working on
   this repository set git's `user.name` and `user.email` to the owner's identity before
   committing"), repeated in `.mlai/CONVENTIONS.md:13` and archived SYSTEM-DESIGN 2.7
   (`Docs/design/archive/SYSTEM-DESIGN.md:287-289`). `Tests/gates/planted.sh:404-431` plants
   19 such messages plus a wrong author and a wrong committer and requires each to be caught.
   **This is a conflict between the session's attribution instruction and the repository
   owner's written rule; it needs the user's explicit decision before the first commit.**
   Do not resolve it unilaterally (neither by committing with trailers, which makes every
   CI run red, nor by silently adopting the owner's identity). Changing the gate would need
   a new ADR superseding ADR-29 plus matching edits to the gate and its planted test.
2. **[V] CI does not run on a plain push to `wave-2d-boot`.** `ci.yml:23-26`: push runs
   only for `main`, `darwin-clean`, `wp/**`; pull requests only when the base is `main`,
   `darwin-clean` or `wave-2-t0-boot`. The branch gets CI through a PR into `darwin-clean`
   (range `BASE..HEAD_SHA`, every non-merge commit judged, `ci.yml:139-140`), or by being
   named `wp/...`.
3. **[V] `make` may be invoked from exactly one file, `Kernel/make.sh`.** Any link/install
   step that needs xnu's Makefiles must go through that script (it forwards extra arguments
   to make, `Kernel/make.sh:132`), not through a new script (section 2.6).

---

## 1. What CI runs

### 1.1 Workflows [V]

| Workflow | Triggers | What |
|---|---|---|
| `.github/workflows/ci.yml` | push `main`/`darwin-clean`/`wp/**`; PR to `main`/`darwin-clean`/`wave-2-t0-boot`; `workflow_run` after `stage1-llvm` (20-29) | jobs `rerun` (36-55), `llvm` (57-98, computes key, requires cache entry), `gates` (100-156), `boot` (158-191) |
| `stage1-llvm.yml` | push/PR with path filters (32-62), weekly, manual | builds + verifies the stage-1 LLVM cache entry, 350 min timeout per job (75, 134) |
| `stage1-buildtools.yml` | push only (`darwin`,`main`,`darwin-clean`,`wp/**`) with path filters (21-39), weekly, manual | `forge bootstrap [--verify] buildtools` |
| `corecrypto.yml` | push (same branches) and **any PR** touching `Kernel/libcc_kext/**`, `Manifests/libcorecrypto/**`, `Manifests/libcc_kext/**`, `Tests/host/libcc_kext*/**` and six `Tools/ci` files (17-47) | host matrix clang-18/gcc-14/arm64/macOS-15, freestanding link, contract gate, benchmark vs parent (fails on a repeated slowdown) |
| `.github/actions/ci-image/action.yml` | composite | loads/builds a `Tools/ci/Containerfile` target; cache key = hash of `Tools/ci/Containerfile` + `action.yml` (line 38); only `darwin-clean` saves (70, 82) |

### 1.2 `Tools/ci/gates.sh <stage-1 LLVM dir> <commit-range>` in order [V]

Runs inside the `gates` image target with the stage-1 LLVM `bin` first on PATH
(`gates.sh:32-37`). `set -euo pipefail`; first failure stops the run.

| Lines | Step |
|---|---|
| 39-61 | rustc version equals `rust-toolchain.toml` channel (`1.97.0`) |
| 63-72 | `Tools/toolchain/buildtools.sh` builds byacc, unifdef, patchseries, mkfat, elf2pe, mig (and `config`, bmake, chimerautils sed/awk); each must resolve to stage 1 |
| 75-76 | `Tests/toolchain/byacc-realloc/run.sh` |
| 78-81 | `bash -n` and `shellcheck` over a fixed glob list (section 2.4) |
| 84-91 | `check-host-tools.sh`, `check-spdx.sh`, `check-format.sh`, `check-layout.sh`, `check-crate-licenses.sh`, `check-vendored-licenses.sh`, `check-corecrypto-contract.sh`, `check-commit-subjects.sh "$RANGE"` |
| 94 | `check-arch.sh` (framework sources for arm64/x86_64/riscv64) |
| 97 | `Tests/apps/cf-string/run-host.sh` |
| 100 | `Tests/tools/run.sh` (host-tool tests; its last case runs `Tests/gates/planted.sh`, `run.sh:1016`) |
| 103 | `Tests/gates/bench-compare-test.sh` |
| 106-121 | loader unit tests: `Tests/boot/{elf-parse,macho-parse,cmdline,acpi-mcfg,video,exit-boot}.sh` |
| 133-134 | `cargo test` and `cargo clippy --all-targets -- -D warnings` for `Tools/forge` |
| 139-148 | forge built for `x86_64-unknown-linux-musl`, must be static |
| 155-170 | `forge test <every test.toml name whose kind is not qemu>` (names read by `Tools/ci/testspec.sh`) |
| 173 | `check-parity.sh` |
| 179 | `forge build -t host byacc unifdef` |
| 190-192 | `forge symbolicate`, `forge build -t riscv64-graphyx`, `forge build sdk` must exit 3 |
| 197-198 | `check-xnu-pristine.sh`, `forge vendors check` |
| 204 | `check-libcorecrypto-link.sh` |
| 213-240 | `forge build -t {x86_64,arm64}-graphyx`: exit 0, no `^error`, every `link_*` edge has a `mach-o ok:` line |
| 246-264 | `forge codesign` sign/verify/tamper |
| 269-276 | `forge kernelcache` refusals |
| 279-293 | **xnu compile floor** + `Tests/iig/driverkit-headers.sh` per arch (section 2.9) |
| 297-302 | read-only forge commands (`graph`, `shell --print`, `sdk`, `audit size`) |
| 306 | `forge audit license` |

`check-quality.sh` is **not** called by `gates.sh` or any `test.toml` [V: grep found only
self-references]; it is only linted. GAP-70 (`Docs/STATUS.md`, "GAP-70 Open, for the CI
owner") records that its baseline drifts.

### 1.3 The `boot` job [V]

`ci.yml:158-191`: checkout, `gates` image, restore stage-1 LLVM, then one container run:
```
PATH="$(Tools/ci/stage1-llvm-bin.sh "$LLVM"):$PATH"
Tests/boot/smoke.sh; smoke-macho.sh; smoke-kernelcache.sh; smoke-arm64.sh; smoke-riscv64.sh
```
(`bash -eu -c`, lines 184-190). Only the stage-1 LLVM is on PATH: no forge, no build tools;
a smoke builds what it needs (`smoke-kernelcache.sh:45-47` builds forge with `cargo build -q`).
`Tests/boot/smoke-macho-arm64.sh` exists but is **not** in the job list. All five boot the
test kernels (`Boot/testkernel`), never xnu. QEMU is TCG (job name, line 159). Neither
`gates` nor `boot` sets `timeout-minutes` (only `stage1-llvm.yml:75,134` = 350 and
`corecrypto.yml` = 90/30 do), so GitHub's default job limit applies ([I]: 360 min).

---

## 2. Checklist

### 2.1 Commits [V unless marked]

Gate: `Tools/ci/check-commit-subjects.sh` (118 lines), called at `gates.sh:91`.

- Subject length <= 72 characters (`LIMIT=72` line 21; check 89-93).
- Subject must match the shell glob `[a-z]*": "*` (lines 94-100): first character a
  lowercase letter and a `": "` in it. E.g. `kernel: link xnu for x86_64`. `Kernel: ...`
  and `Fix the thing` fail.
- Author and committer, as `Name <email>`, must both equal `Tools/ci/commit-owner`
  (lines 40-47, 101-107).
- No line of the message may match, case-insensitively (line 109):
  - `\b(claude(-code)?|anthropic|openai|chatgpt|gpt-?[0-9]+|codex|copilot|gemini|aider|codeium|tabnine|windsurf|deepseek|grok|devin|llama|mistral|qwen|llms?)\b` (line 49);
  - a line starting `Co-authored-by:`, `Co-developed-by:`, `Assisted-by:`, `Helped-by:`,
    `Generated-by:`; a line starting `<generated|made|created|written|produced|drafted|assisted|helped> with|using `;
    `... by|via|with|using [` / `cursor` / `an AI|assistant|model|tool`; the bare word
    `ai`; `coding assistant`, `code agent`; `language model` (lines 57-58).
  - Side effect: a message that merely mentions e.g. "Claude Desktop", "Gemini", "llm" or
    the word "AI" fails too. "Generated by byacc from grammar.y" is accepted
    (`planted.sh:398-400`).
- Merge commits are skipped (`git rev-list --no-merges`, line 75; ADR-58,
  `DECISIONS.md:1263`). Commits up to baseline `5112c72bc` are excluded when that commit
  exists (lines 34-38; ADR-32).
- Range in CI (`ci.yml:127-149`): PR -> `BASE..HEAD_SHA`; push -> `BEFORE..HEAD`; new
  branch -> `origin/darwin-clean..HEAD`. **Every** commit in the range is judged, so a bad
  commit cannot be fixed by a later one; it must be rewritten before pushing.
- Style rules that no script checks [V text, I enforcement]: imperative subject naming the
  subsystem, body says why in plain sentences (SYSTEM-DESIGN 2.7, archive lines 280-285).
- Review gate (archive lines 275-278): a change merges only when someone who did not write
  it scores it >= 8/10 (correctness, tests, design fit, readability, hygiene; 0-2 each,
  none 0); score and one-line reasons go in the merge commit message. Not machine-checked.
- Trailers: **none of the session's two trailers is accepted** (finding 0.1). No trailer
  is required by the gate.

### 2.2 SPDX headers [V]

Gate: `Tools/ci/check-spdx.sh`; the same rule in `forge audit license`
(`Tools/forge/src/license.rs:253` `judge_owned`).

- Scope: every **tracked** file (`git ls-files`, line 139) outside the `path` of a VENDORS
  entry. Untracked files are invisible until `git add`.
- `SPDX-License-Identifier: <expr>` must appear in **line 1 or line 2** (`header_lines=2`,
  lines 30, 112); a shebang takes line 1, SPDX goes on line 2. The expression is judged by
  `Tools/ci/licence-policy.txt`.
- Our own files: `BSD-2-Clause` (ADR-26, `DECISIONS.md:273-278`). Every existing file
  also carries `Copyright (c) 2026 The GRAPHYX Authors` on the next line (convention; the
  gate does not check it).
- Comment syntax per type (ADR-37, `DECISIONS.md:491-501`): `<!-- -->` Markdown/SVG; `#`
  shell, TOML, YAML, `.gitignore`, `.clang-format`, `series`, `_PROVENANCE`/`PROVENANCE`,
  patches; `//` or `/* */` C, assembly, Objective-C, linker scripts, Rust.
- A patch carries the licence **of the file it patches**; a patch that adds a file to xnu
  takes the licence of the files beside it (ADR-37; in practice existing xnu patches use
  `APSL-2.0`, `APSL-1.0` or `BSD-2-Clause` for build-glue files, see
  `Manifests/xnu/patches/*`).
- A NUL byte in the first 8192 bytes is an error even for an exempt file (lines 88-94), so
  **no binary file can be tracked** outside a vendored tree (no firmware blobs, disk
  images, prebuilt Mach-O, binary golden files).
- A file that cannot carry a comment (e.g. JSON) needs a line in
  `Tools/ci/spdx-exempt.txt` with its reason, justified by an ADR (file header lines 1-14;
  error text lines 164-169). An exempt entry that matches no tracked file is itself an
  error (lines 157-162).

### 2.3 Formatting [V]

Gate: `Tools/ci/check-format.sh`. There is **no shfmt gate** (no reference anywhere).

- `rustfmt --check --edition 2021` over `Tools/forge/src/**/*.rs` and `Tools/*/tests/**/*.rs`
  (lines 74, 85).
- `clang-format --dry-run -Werror` over every tracked `*.c *.h *.m *.mm` outside VENDORS
  paths, `Kernel/xnu/*`, `Tools/mig/*`, `Tests/fixtures/mig/golden/*`, `build/*`
  (lines 63-71, 92-110). Style is `/.clang-format`: LLVM base, 100 columns, 4 spaces,
  Stroustrup braces, `PointerAlignment: Right`, `SortIncludes: CaseSensitive`.
- **Not** covered: `.cc/.cpp/.hh` (so `Tools/iig/src`), `.S`, shell, TOML, Markdown.
- The clang-format major must equal the one `Tools/ci/Containerfile` pins
  (`clang-format-18`, Containerfile line 88; check at format lines 38-49); any other major
  is a hard error, not a skip.
- Patches under `Manifests/*/patches` are not C files to this gate; code inside a patch is
  not formatted-checked (xnu's own style applies).

### 2.4 Shell lint [V]

`gates.sh:78-81`: `bash -n` then `shellcheck` (default severity, no `.shellcheckrc`, any
finding fails) over exactly:
`Tools/ci/*.sh Tools/toolchain/*.sh Tools/toolchain/*/*.sh Tests/gates/*.sh Tests/tools/run.sh
Tests/forge/*/*.sh Tests/probes/run.sh Tests/boot/*.sh Tests/toolchain/*/*.sh Tests/iig/*.sh
Manifests/mig/tests/*.sh Boot/*.sh Kernel/make.sh`.

- A new `Tests/boot/<name>.sh` or `Boot/<name>.sh` is linted automatically.
- A script elsewhere (`Tests/boot/<dir>/run.sh`, e.g. the existing `Tests/boot/t0/run.sh`;
  `Tests/host/*/run.sh`; a new `Kernel/<x>.sh`) is **not** linted unless both glob lists
  in `gates.sh` are extended. Extending them is the expected move for a new script
  location [I].
- Several gates must also run under macOS bash 3.2 (comments in `gates.sh:40-43`,
  `check-layout.sh:22-25`, `check-parity.sh:13`): no associative arrays / `mapfile` /
  `${var,,}` in those. `sed` and `awk` are banned in command position everywhere, so text
  processing is done with bash builtins, `grep`, `tr`, `sort`, `od`, `jq`.

### 2.5 Layout gate [V]

Gate: `Tools/ci/check-layout.sh`, table `Tools/ci/layout.txt`, prose `Docs/DESIGN.md` 3.2
(`check-layout.sh:39-40`; `.mlai/CONVENTIONS.md:17` still names
`Docs/design/SYSTEM-DESIGN.md`, which is stale).

- Kinds (`layout.txt:7-21`): `dir` (no manifest; every subdirectory declared), `group`
  (subdirectories declared), `comp` (source root; needs `Manifests/<basename>/manifest.toml`
  or `PROVENANCE`; must not contain `manifest.toml`, `_PROVENANCE`, `upstream/`), `tool`
  (needs its own `manifest.toml`), `part` (free-form contents), `new` (must stay absent).
- Only directories holding at least one **tracked** file exist to the gate (lines 144-158).
- Failures: undeclared top-level directory (169-176; dot-dirs and `build` exempt);
  undeclared direct child of a `dir`/`group` (223-238); a `Manifests/<x>` with no `comp`
  named `<x>` (232-235); a `new` that exists (183-187); any path component `Legacy`
  (148-152); a declared directory whose basename does not occur in DESIGN.md section 3.2
  (241-264, plain substring match).
- **To add a directory**: add `<kind> <path>` to `Tools/ci/layout.txt` **and** name it in
  `Docs/DESIGN.md` section 3.2, in the same commit (`layout.txt:23-26`). A `dir` with no
  component yet carries a README saying what lands there (`layout.txt:28-31`).
- No declaration is needed for: new files anywhere; subdirectories of a `part`
  (`Tests/boot`, `Tests/host`, `Tools/ci`, `Boot/loader`, ...), `comp` or `tool`;
  subdirectories of `Manifests/xnu` (e.g. `patches/<series-dir>`).
- Relevant current declarations: `Kernel` is `dir` with `comp Kernel/xnu`,
  `comp Kernel/libcc_kext`, `dir Kernel/Extensions` (so each kext directory must be
  declared, and as a `comp` needs `Manifests/<kext>/manifest.toml`); `Boot` is `dir` with
  six `part` children (a seventh `Boot/<x>/` must be declared); `Images` is `new` (creating
  it means re-declaring it `comp`/`group`); `Tools/toolchain` is a `group` of `tool`s.

### 2.6 Host-tool deny list [V]

Gate: `Tools/ci/check-host-tools.sh`; rule ADR-17/ADR-48, tooling boundary in archived
SYSTEM-DESIGN 2.2 (lines 146-173).

- Scanned (lines 48-57): tracked `*.sh *.bash *.yml *.yaml *.mk`, any `Makefile`,
  `Makefile.*`, `CMakeLists.txt`, `*.cmake`, `Containerfile`; `*.rs`; `*.py`; and the `run`
  value of every `Tests/**/test.toml`. VENDORS paths, `Kernel/xnu`, `Tools/mig`, `build`
  are skipped. Lines whose first non-blank is `#` are ignored (line 83); trailing comments
  are not.
- `legacy_deny` (line 37): `gcc g++ cc c++ cpp bison yacc make m4 patch objcopy objdump
  readelf ranlib nm ld ar gdb autoconf automake libtool gperf`. These are matched in
  command position **and after any blank followed by a blank or end of line** (line 149).
  I replayed that regex: `echo "cannot make directory"`, `echo "link with ld now"` and
  `echo "we patch nothing"` all hit. So these bare words must not appear as a
  whitespace-delimited word on any non-comment line of a script, workflow or Makefile,
  even inside a string. `llvm-objdump`, `ld64.lld`, `llvm-nm` are fine.
- `strict_deny` (line 42), command position only: `busybox flex lex perl* sed gsed awk
  gawk mawk nawk original-awk gmake gpatch as strip size strings addr2line c++filt elfedit
  gprof* dwp ld.bfd ld.gold gold grub*-...`. Also via wrappers (`sudo env xargs timeout
  exec command which ...`, line 101), `sh -c`, `find -exec`, `#!` lines (157), cross
  triples (`x86_64-linux-gnu-ld`, line 116).
- `component_deny` (line 43): `cmake`, `python`/`python3` in command position, allowed
  only under `Tools/toolchain/llvm/*`, `Tools/toolchain/swift/*`, `stage1-llvm.yml`
  (164-167). So no Python or CMake in boot/image/test scripts even though `python3` is in
  the image.
- `apt-get` allowed only in `Tools/ci/Containerfile` and `stage1-llvm.yml` (159-162).
- Rust: `Command::new("<denied>")`, shells/wrappers running one, and ninja `command =`
  strings (201-220). Python: `subprocess.*`/`os.system` (222-233).
- Exemptions are exact names in exact files (lines 133-148):
  - **GNU make**: `Kernel/make.sh` only (`deny` and `loose` drop `make`, line 146), and
    the word `make` as a package name in `Tools/ci/Containerfile` (`loose` only, line 147;
    `RUN make` is still caught). ADR-60 (`DECISIONS.md:1298-1338`): the list of components
    built with GNU make "is exactly: **xnu**. A second name is a new ADR". Planted proof:
    `Tests/gates/host-tool-plants.txt:114-129` (`make` in `Kernel/other.sh`,
    `Libraries/libfoo/build.sh`, `RUN make` are caught; `gmake`/`sed`/`awk`/`patch` inside
    `Kernel/make.sh` are caught).
  - **csh**: not on any deny list; it is tcsh (BSD-3-Clause) from the image
    (Containerfile lines 82-84, 93; ADR-69 `DECISIONS.md:1389`). `Kernel/make.sh:31`
    requires `csh` on PATH.
  - **sed/awk inside the xnu build**: not exempt. `Kernel/make.sh:29-42` puts
    `<buildtools>/libexec/bsdutils` (FreeBSD sed, one-true-awk from chimerautils) first on
    PATH and refuses to run if `sed`/`awk` resolve elsewhere; the names appear only in a
    `for tool in ...` word list, which the gate treats as data (lines 84-92, 126).
  - Whole-file skips: three `Tests/host/libcc_kext_*/run.sh`, `corecrypto.yml`,
    `check-freestanding-link.sh`, `check-libcorecrypto-link.sh` (133-142).
- The image build itself fails if `gcc g++ cc c++ cpp patch gawk bison yacc flex lex m4
  autoconf automake libtool gperf gdb ld ld.bfd ld.gold as ar ranlib nm objcopy objdump
  strip` exists in the gates target (Containerfile line 126).
- `perl` is denied; ADR-69 notes `config/newvers.pl` therefore has no runner and
  `version.c` "does not compile and counts as a failure" (`DECISIONS.md:1396-1397`). A
  linked kernel needs a native replacement for that step [I].

### 2.7 Vendored trees and xnu patches [V]

- `Kernel/xnu` is pinned in `VENDORS:19-29` (tag `xnu-12377.121.6`, commit `ac9718fb...`,
  tree `d789f639...`, `patches = "Manifests/xnu/patches"`, long `prune` list). Never edit
  it (ADR-10, `DECISIONS.md:96-100`).
- `Tools/ci/check-xnu-pristine.sh` (`gates.sh:197`): VENDORS tag = `[vendored] tag` in
  `Manifests/xnu/manifest.toml` (38-53) = `* Tag:`/`* Commit:` in `Manifests/xnu/PROVENANCE`
  (55-67); `git rev-parse HEAD:Kernel/xnu` = pinned tree (69-72); and
  `git status --porcelain --ignored=matching --untracked-files=all -- Kernel/xnu` is empty
  except ignored `.DS_Store` (74-91). **Any stray, untracked or ignored file under
  `Kernel/xnu` fails**, including build droppings. `forge vendors check` (`gates.sh:198`)
  repeats the tree-id and provenance comparison and that pruned paths stay absent.
- **Adding a patch**:
  1. Put it in `Manifests/xnu/patches/` either as one file (precedent:
     `arm64-without-implicit-sme`, no extension) or as a directory of `NNNN-*.patch` files
     (only `*.patch` files in a directory are applied, sorted by name:
     `Tools/forge/src/patch.rs:157-166`).
  2. Add its name (file or directory, relative to the patches dir) to
     `Manifests/xnu/patches/series`, one per line, apply order; `#` lines and blanks are
     ignored; an entry that does not exist is `E-PATCH` (`patch.rs:146-173`).
  3. Head the patch with `# SPDX-License-Identifier: <licence of patched file>` and
     `# Copyright ...` in the first two lines, then `# why:` and `# fate:` lines (ADR-10;
     archive SYSTEM-DESIGN 2.5 lines 216-219). Everything before the first `--- ` line is
     ignored by patchseries. **No gate checks for `why:`/`fate:`** (grep for `fate` in
     `Tools/forge/src`, `Tools/ci`, `Tests/gates`, `Tests/tools`, `Tests/forge` finds nothing);
     it is a review rule that all nine existing patches follow.
  4. Do not put generated or GPL-tool output in a patch; generated files are build outputs
     (ADR-10, ADR-17).
- **patchseries format** (`Manifests/mig/patchseries.c`, 369 lines; applied as `patchseries -p1
  <patch>` in the copy, `patch.rs:95-99`):
  - unified diff only: a `--- ` line directly followed by `+++ ` (line 358); target path
    from the `+++` line, one component stripped;
  - **no fuzz and no offset**: each hunk applies at exactly its `-<start>` line and
    context/removed lines must match byte for byte (lines 255-283: "context mismatch",
    "removed line not found"); hunk counts must be exact ("hunk line count mismatch",
    293-296); hunks in ascending order ("overlapping hunks", 258);
  - new file via `--- /dev/null`; refuses an existing target (208-220); created 0644 (no
    executable bit);
  - no deletion, rename, mode change or binary support;
  - a hunk body ends at the first **empty** line (`pl[i].n > 0`, line 264), so a blank
    context line must be a single space; an editor that strips trailing whitespace
    breaks the patch. A removed/added line whose text begins `-- ` (so the patch line
    starts `--- `) also ends the hunk;
  - zero-context hunks are accepted (see `kalloc-type-host-clang`, `@@ -70,1 +70,19 @@`).
- **Verification of patches**: there is no separate "patch gate". They are exercised when
  `forge build xnu --ninja-only` makes the patched copy (`Kernel/make.sh:48`, run by the
  compile-floor step `gates.sh:282`, and by `forge test byacc-grammars`); a patch that does
  not apply is `E-PATCH` and fails the run. They are also SPDX-checked as owned files.
- The copy carries a stamp of pinned tree id + patch hashes (`patch.rs:53-63`). A copy
  made with a different series is refused with `E-STALE-COPY ... move it aside and build
  again` (64-83): **every change to the series needs a fresh run directory**, i.e. a full
  xnu rebuild; there is no incremental path through `Kernel/make.sh`.
- Other vendored trees (`Libraries/*`, `Frameworks/*`, `Commands/*`, `Services/*`,
  `Tools/mig`) follow the same rule with `Manifests/<component>/patches`.
- A new vendored tree needs a `[[vendor]]` entry in `VENDORS`, a `PROVENANCE`, a layout
  line, and regenerated fingerprints (`Tools/ci/check-vendored-licenses.sh --write`, which
  refuses to record a prohibited id).

### 2.8 Licence gates [V]

- Policy file `Tools/ci/licence-policy.txt`: `allow` list lines 35-66 (0BSD, APSL-1.0/1.1/
  1.2/2.0, BSD-2/3/4-Clause and the FreeBSD/NetBSD spellings, MIT, Apache-2.0, Zlib, ISC,
  CC0-1.0, LicenseRef-PublicDomain, BSL-1.0, FTL, libpng-2.0, X11, bzip2-1.0.6, IJG,
  libtiff, ZSH, curl, Less, SCOWL, OpenSSL, Unicode-3.0), exception `LLVM-exception` (89),
  `prohibit MPL GPL LGPL AGPL CC-BY-SA GFDL` (68-73), licence-text phrases (75-87). A
  prohibited family fails an expression even inside `OR` (ADR-33). Adding an id needs an
  ADR (line 17). CDDL is not listed (lines 30-33).
- `check-spdx.sh` (owned files), `check-crate-licenses.sh` (every crate `cargo tree
  --locked` resolves), `check-vendored-licenses.sh` (fingerprints in
  `Tools/ci/vendored-licenses.txt`: a new licence file/header, a changed sha256 or a
  vanished licence in a vendored tree fails; whole-tree scan for prohibited texts),
  `forge audit license` (`gates.sh:306`), `forge vendors check`.
- Source rules not expressible as a gate: no Apple proprietary SDK input (ADR-13,
  `DECISIONS.md:159-163`); no closed Apple code; Apple's corecrypto is not redistributable
  and the MPL-2.0 NeoDarwinOS/PureDarwin corecrypto is a design reference only, no file
  copied (ADR-12 amendments, `DECISIONS.md:128-157`); PureDarwin code only per file under
  its own permissive licence, MPL-only/GPL/LGPL/CDDL/unlicensed files not taken, its
  in-place xnu edits re-cut as patches (ADR-27, `DECISIONS.md:287-300`); GPL projects may
  be studied only via a written spec in `Docs/spec/` (ADR-48, `DECISIONS.md:1098-1107`);
  behaviour never learned by disassembling Apple binaries (`Docs/DESIGN.md:152-153`).

### 2.9 xnu compile floor [V]

- File `Tools/ci/xnu-compile-floor.txt`: `<arch> <floor>` lines, currently `x86_64 900`,
  `arm64 55`.
- `gates.sh:279-293`: for each line, `out=$(FORGE="$FORGE" Kernel/make.sh "$arch" "$xnu_run")`
  into a fresh `build/gates/xnu.XXXXXX`; the **last stdout line** is parsed with
  `read -r _ _ _ units _`, i.e. the 4th word of
  `xnu make <arch>: <units> units compiled, <failed> failed, make exit <code>, log <path>`
  (`Kernel/make.sh:140`). `units < floor` fails; `units > floor` prints
  `notice: ... raise it`; equality is silent.
- `units` = count of `*.o` and `*.cpo` under the object root, `SETUP` excluded
  (`Kernel/make.sh:135`).
- Rule: "The floor only rises" (ADR-69, `DECISIONS.md:1403-1406`). Raise it in the same
  commit that raises the count; never lower it.
- Consequences for W2d:
  - `Kernel/make.sh` must keep printing that last line in that shape, and must exit 0 for
    the gate to reach the comparison (`set -e` + command substitution), unless `gates.sh`
    is changed in the same commit to assert a link instead. ADR-69 explicitly rejected
    asserting a link "until GAP-15 closes"; once the kernel links, the natural change is to
    add the link assertion and record it in GAP-15/a new ADR [I].
  - The script currently runs `make -k` and seeds `kextsymboltool`, `setsegname`,
    `installfile` as `false` (`Kernel/make.sh:103-107`), so a link that reaches them fails
    by design (ADR-69).
  - The uncommitted `yacc_parser` block (`Kernel/make.sh:58-90` in the working tree) exits
    1 if a parser output already exists in the copy, so the script cannot be re-run in the
    same run directory.
- The same loop then runs `Tests/iig/driverkit-headers.sh` against
  `$xnu_run/<arch>-graphyx/xnu/obj/EXPORT_HDRS` (`gates.sh:291-292`).

### 2.10 Other gates that W2d work can trip [V]

- `Tests/**/test.toml` schema is strict (`Tools/ci/testspec.sh:72-125`): only keys `name
  kind run expect timeout arches`, single-line values; anything else is fatal for the
  gates. `expect` must equal one whole output line (`Tools/forge/src/testrun.rs:231`). Kinds
  other than `qemu` run inside the gates job; `qemu` kinds are skipped there
  (`gates.sh:149-158`).
- Counted expectations that must be updated with the code: `Tests/tools/test.toml:9`
  (`host tool tests: 241 passed, 0 failed`; "update it with every case run.sh adds or
  removes"), `Tests/boot/t0/test.toml:10` (`t0: 16 checks passed, 0 failed`),
  `Tests/forge/negative/test.toml` (18 in the working tree), `Tests/forge/codesign/test.toml`
  (20).
- `Tests/boot/t0` is `kind = "script"` (`test.toml:8`): it only builds and inspects the
  static Mach-O; `run.sh:9-13` says `--boot` stays out "until GAP-12..GAP-16 and GAP-07 are
  closed". The harness compiles with `--target=<arch>-unknown-macos26.5`, `-static
  -nostdlib`, `-Wall -Wextra -Werror -Wshadow -Wconversion` (`run.sh:44-49`).
- `check-corecrypto-contract.sh` (every libcc_kext unit compiles against
  `Kernel/libcc_kext/include/corecrypto` alone; ratchet list
  `Tools/ci/corecrypto-contract.txt` is empty and may only shrink);
  `check-libcorecrypto-link.sh` (`Tools/ci/libcorecrypto-symbols.txt`: no undefined
  symbol allowed); `check-freestanding-link.sh` in `corecrypto.yml`
  (`Tools/ci/freestanding-symbols.txt`: only `memcpy memmove memset memcmp strlen bzero`).
  Each libcc_kext module needs its own `Tests/host/libcc_kext_<module>/` suite with
  expected values from the standard (`.mlai/CONVENTIONS.md:21`).
- `check-parity.sh`: framework `@interface`/`@protocol` counts may not shrink (not a
  kernel concern).
- `cargo clippy -- -D warnings` and `cargo test` for any `Tools/forge` change. ADR-50
  (`DECISIONS.md:1131-1138`) freezes `Tools/forge` ("No new `forge` subcommands, flags or
  manifest schema"); ADR-62, ADR-71 and the uncommitted ADR-72 still cite it as in force
  and justify themselves as removals. New forge capability for W2d therefore needs its own
  ADR [I on how strictly the owner applies it].
- Whole-tree `forge build -t <arch>-graphyx` must exit 0 with a `mach-o ok:` line per link
  edge (`gates.sh:213-240`): a new component manifest that does not build breaks the gate.

### 2.11 Planted tests [V]

- `Tests/gates/planted.sh` (972 lines; run by `Tests/tools/run.sh:1016`, hence by
  `gates.sh:100` and `forge test host-tools`): plants each defect in a throwaway git tree and
  requires the gate to fail **and name the planted file**. Covered: host-tool gate (+
  forms from `host-tool-plants.txt`, + the full deny matrix 675-702), testspec, SPDX,
  format, commit, pristine, crate licence, vendored licence, layout.
- Is a planted case required for a new gate? Not machine-enforced. It is the stated
  practice: `planted.sh:5-7` ("a gate that cannot fail proves nothing"),
  `.mlai/CONVENTIONS.md:12`, and ADR-60 ("This exception lands with the runner, in that
  commit and its planted test", `DECISIONS.md:1318-1324`). Treat it as required for
  (a) any new rule-type gate and (b) **any new exemption or deny-list change** in an
  existing gate. Gates without a plant in `planted.sh` exist (arch, parity, contract,
  compile floor) [V], so a boot smoke does not need one, but it must be able to fail:
  assert exact serial lines and the exit status, as the existing smokes do.
- `planted.sh` copies `Tools/ci/layout.txt` and `Docs/DESIGN.md` as its layout fixture
  (18-24, 843-962), so a layout change that is internally inconsistent fails here too.
- If a new case is added to `Tests/tools/run.sh` itself, bump the `241` in
  `Tests/tools/test.toml`. Cases added inside `planted.sh` do not change that count (it is
  one `ok` in `run.sh`).

### 2.12 Documentation duties [V]

- `Docs/STATUS.md:5-9`: the only status document; "update it in the same commit as the
  code it describes"; gaps `GAP-NN` and bugs `BUG-NN` are permanent numbers; a closed item
  is marked closed, never deleted. Format: `- GAP-NN <Open|Closed>...` under the subsystem
  heading in "Gaps by subsystem"; `- **BUG-NN** ...` under "Bugs".
  - Highest in use: **GAP-70**, **BUG-34**. Next free: **GAP-71**, **BUG-35**.
  - Kernel entries W2d will update: GAP-15 (no link; STATUS ~line 995), GAP-16
    (`libfirehose_kernel`), GAP-07 (no Darwin program), GAP-48.
- `Docs/DECISIONS.md:6-10`: one entry per decision; changed by adding a superseding entry
  (dated amendments exist, e.g. ADR-12). Format `### ADR-NN — title`, `**Accepted
  (date[, owner decision]).**`, body, `*Rejected:*` alternatives. Entries are not in
  numeric order in the file (63-68 sit between 41 and 42).
  - Committed: ADR-01..ADR-71. The working tree already adds **ADR-72** ("forge's build hook
    contract is removed", uncommitted, `DECISIONS.md:1481`). Next free: **ADR-73**
    (coordinate with the session that owns ADR-72).
  - Decisions that need an ADR by the documents' own words: a new licence id
    (`licence-policy.txt:17`); a second user of GNU make (ADR-60); an SPDX exemption
    (`spdx-exempt.txt` header); MPL/CC-BY-SA admission (`DESIGN.md:173`); new forge capability
    (ADR-50).
- `Docs/DESIGN.md` 3.2 must change with `Tools/ci/layout.txt`.
- `Tests/tools/run.sh:353-364` checks a few document paths; `Kernel/README.md` and
  `Kernel/Extensions/README.md` describe the kernel build and are partly stale
  (`Kernel/Extensions/README.md` still links `../patches/`); fix what you touch.
- "No stubs" (archive SYSTEM-DESIGN 2.4, lines 202-208): a function that reports success
  without doing the work is forbidden; an unfinished component is absent or
  `state = "incomplete"` with real errors and its gaps listed in its README; "a test that
  documents a gap fails when the gap closes".

### 2.13 AGENTS.md [V]

`AGENTS.md:6-24`: build/test/check commands must not delete or overwrite (no `rm`, no
`clean`, no `>` onto an existing file); every run builds into a new `.scratch/<what>/<run>`
(`BUILD_DIR`, `--root`, `cargo --target-dir`); never reuse `build/` or
`Tools/forge/target/`; root-owned leftovers are fixed with `chown`, not deletion; report
something as passing only after running it in the same task, quoting command and exit
status, otherwise write "Not verified:".

---

## 3. CI toolchain, cache and a boot smoke for real xnu

### 3.1 Where the compiler comes from [V]

- The gates image has no compiler (Containerfile lines 9-14). `ci.yml` job `llvm` computes
  the key inside the `stage0` image with `Tools/toolchain/llvm/key.sh` (line 78) and
  requires an existing Actions cache entry `stage1-llvm-<arch>-<key>`
  (`fail-on-cache-miss: true`, lines 83-90). `gates` and `boot` restore
  `build/toolchain/<key>` and validate it with `Tools/ci/stage1-llvm-bin.sh` (stamp
  `.stage1-ok`, `tools.sha256` re-hash).
- If the key has no entry, CI fails first; `stage1-llvm.yml` builds it (STATUS.md ~line 880
  records about 70 minutes cold plus 70 for the verify; each job is capped at 350 min) and
  `ci.yml` re-runs through `workflow_run` (only once that trigger exists on the default
  branch, `ci.yml:13-19`). Caches are branch-scoped: a PR reads its own ref and its base
  (`stage1-llvm.yml:26-29, 47-48`).

### 3.2 Files that move the LLVM key = multi-hour rebuild. Do not touch without need [V]

`Tools/toolchain/llvm/key.sh:21-23, 34-42` hashes:

1. `Tools/toolchain/stage1.sh`
2. `Tools/toolchain/fetch-pruned.sh`
3. `Tools/toolchain/host-tool.sh`
4. `Tools/toolchain/llvm/_PROVENANCE`
5. `Tools/toolchain/llvm/fetch.sh`
6. `Tools/toolchain/llvm/build.sh`
7. `Tools/toolchain/llvm/host-triple.cmake`
8. `Tools/toolchain/llvm/hash-tools.sh`
9. `Tools/toolchain/llvm/key.sh`
10. the `prune` list of the `llvm-project` entry in `VENDORS` (only that value; other
    VENDORS edits do not move the key)
11. the version line, bytes and loaded shared objects of `cmake ninja clang clang++ ld.lld
    llvm-ar llvm-ranlib` in the `stage0` image, i.e. indirectly
    `Tools/ci/Containerfile`'s `BASE` digest, `SNAPSHOT` and any package change that
    alters those binaries or their libraries.

Even a comment or SPDX-header edit in 1-9 moves the key (that is why
`Tools/toolchain/llvm/_PROVENANCE` is SPDX-exempt, `spdx-exempt.txt:39-42`).

Files that only **start** `stage1-llvm.yml` (path filter lines 35-46) without moving the
key, so the cached entry is found and the verify is skipped on push/PR (130-132):
`Tools/forge/src/bootstrap.rs` (already modified in the working tree), `Tools/ci/Containerfile`,
`.github/actions/ci-image/**`, `.github/workflows/stage1-llvm.yml`,
`Tools/toolchain/llvm/manifest.toml` is excluded.

Cost of touching `Tools/ci/Containerfile` or `ci-image/action.yml` even when the LLVM key
stays put: the image cache key changes (`action.yml:38`), only `darwin-clean` saves images
(70, 82), so every job of every run on the branch rebuilds the image from
`snapshot.ubuntu.com`, which the recipe itself documents as flaky (Containerfile 46-52).
[I] Adding an apt package that pulls no new version of the hashed tools' libraries leaves
the LLVM key unchanged, because all versions are pinned to `SNAPSHOT`; confirm by running
`key.sh` in the rebuilt `stage0` image before pushing.

Build-tools key (`Tools/toolchain/buildtools/key.sh:31-43`): `Tools/toolchain/buildtools/**`,
`buildtools.sh`, `fetch-pruned.sh`, `host-tool.sh`, `Manifests/mig/{build.sh,PROVENANCE,
patchseries.c,patches/**,scanner/**,include/**}`, `Tools/mig/**`, `Tools/forge/deployment-version`,
`Boot/mkfat/mkfat.c`, `Boot/elf2pe/elf2pe.c`, the byacc/unifdef/bmake/chimerautils pins and
the clang/ld.lld bytes. Moving it is cheap: the gates build these tools themselves on every
run (`stage1-buildtools.yml:9-11`).

### 3.3 What the gates image contains [V: `Tools/ci/Containerfile`]

Ubuntu 24.04 by digest, packages at snapshot `20261127T000000Z` (lines 15-16). Installed
(88-93): `libc6-dev libgcc-13-dev libstdc++-13-dev clang-format-18 ninja-build
qemu-system-x86 qemu-system-arm qemu-system-misc qemu-user` + arm64/riscv64 cross libc and
libgcc, `ovmf qemu-efi-aarch64 qemu-efi-riscv64 opensbi`, `git curl ca-certificates openssl
python3 shellcheck file jq make tcsh`; Rust 1.97.0 with rustfmt, clippy and the
`x86_64-unknown-linux-musl` target (108-118).

| Asked | Answer |
|---|---|
| qemu | yes: `qemu-system-x86`, `qemu-system-arm` (aarch64), `qemu-system-misc` (riscv64), `qemu-user` |
| OVMF / AAVMF | yes: `ovmf` (`/usr/share/OVMF`, used by `Boot/run.sh:14,50`), `qemu-efi-aarch64`, `qemu-efi-riscv64`, `opensbi` |
| GNU make | yes, `make`, host program for `Kernel/make.sh` only (82-84) |
| csh | yes, `tcsh` ([I] it provides the `csh` name the runner looks up; the gates already run `Kernel/make.sh`, which requires `csh`) |
| compiler / linker / binutils | none in `gates`; stage-1 clang, lld, ld64.lld and llvm-* come from the cache. The build fails if a GNU tool appears (126-128) |
| image tooling | none for HFS+/APFS/DMG/GPT/ISO; FAT ESP images are made by our own `Boot/mkfat` and `Boot/image.sh` |
| python3 | installed, but scripts may not invoke it (section 2.6) |

Anything needed to build a root filesystem or disk image for xnu must therefore be our own
tool or a permissively licensed one, because image tools are "build tooling" under archived
SYSTEM-DESIGN 2.2 (lines 150-158); QEMU and firmware are "test executors" and may be
anything (lines 164-165).

### 3.4 Adding a boot smoke for real xnu [V facts, I plan]

Facts:
- The existing pattern is a script `Tests/boot/smoke-<what>.sh` listed in `ci.yml:186-190`,
  plus optionally a `test.toml` with `kind = "qemu"`, `arches`, `timeout`, `expect`
  (`Tests/boot/test.toml`) so `forge test <name>` runs it locally; the gates job skips qemu
  kinds.
- A `Tests/boot/*.sh` or `Boot/*.sh` script is shellchecked and host-tool-scanned
  automatically; `ci.yml` is host-tool-scanned too.
- `Boot/run.sh` hard-codes `-machine q35 -cpu max -m 512 -display none -serial file:...
  -no-reboot`, pflash OVMF, an IDE raw disk, `timeout --foreground 90` (lines 13-15,
  74-86), accepts status 124 and then judges the serial log with `Boot/expect-probe.sh`
  for the test kernel's probe line (90-98). It is test-kernel specific.
- The boot job has no forge and no build tools on PATH, and shares nothing with the gates job
  (separate runners, no artifacts).
- Smokes build into `build/boot-smoke*.XXXXXX` or `$BOOT_BUILD_DIR`, never over an earlier
  run (`smoke.sh:8-18`).

Plan that fits those facts:
1. `Tests/boot/smoke-xnu.sh` (x86_64 first): run `Tools/toolchain/buildtools.sh`, put
   `$(Tools/toolchain/buildtools.sh --print-bin)` on PATH, build forge with cargo into the run
   directory, call `Kernel/make.sh x86_64 <run>` (the only place make may run) extended to
   link, wrap with `forge kernelcache` if the loader needs a collection, build the ESP with
   `Boot/image.sh`, boot with a new `Boot/run-xnu.sh` (or new options on `Boot/run.sh`)
   and assert the T0 serial lines and exit status 42.
2. Add it to the `boot` job list in `.github/workflows/ci.yml` (not an LLVM key input, not
   a `stage1-llvm` trigger). Give the job an explicit `timeout-minutes`.
3. Add `Tests/boot/xnu/test.toml` (`kind = "qemu"`, `arches = ["x86_64"]`, `timeout`),
   and flip `Tests/boot/t0` from artifact-only to booted as its own header promises.
4. Update STATUS (GAP-15, GAP-07, new GAP numbers from 71), and add an ADR (from 73) for
   whatever changes a recorded decision (link assertion replacing/adding to the floor,
   any new forge capability, any new host tool).

Time budget [I unless cited]:
- The gates job already compiles xnu for both arches on each run (`make -k -j$(nproc)`,
  `Kernel/make.sh:120`); a boot smoke that builds xnu again doubles that. Options: accept
  the duplicate build for x86_64 only; make `boot` depend on `gates` and pass the kernel as
  an artifact; or move the compile floor and the boot into one job. No duration for the
  xnu step is recorded in STATUS.md; measure before choosing.
- No KVM is assumed (TCG). Use an explicit QEMU `timeout` and a `test.toml` `timeout`
  (existing: 90 s per QEMU run, 600 s for `boot-smoke`). `smoke-kernelcache.sh:59` already
  uses `--mem 6G`, so several GB of guest RAM is acceptable on the runner.
- First-run failure mode to expect: `buildtools.sh` fetches byacc, unifdef, bmake and
  chimerautils from GitHub at run time, so the boot job gains a network dependency it does
  not have today.

---

## 4. Running the gates locally without docker

Local facts [V]: docker CLI exists but no daemon; `/usr/bin/clang-format` is 18.1.3;
`/home/user/toolchains/llvm/bin/clang-format` is 21.1.6; rustc/clippy 1.97.0 with musl
targets; shellcheck 0.9.0; GNU Make 4.3; `csh`/`tcsh`; QEMU 8.2.2 (x86_64, aarch64);
`/usr/share/OVMF/OVMF_CODE_4M.fd`; no `/dev/kvm`; 4 CPUs; build tools already at
`build/toolchain/buildtools-025d14c4.../bin`; `FORGE=Tools/forge/target/release/forge`.

`Tools/ci/gates.sh` cannot run as a whole here: `/home/user/toolchains/llvm` is not a
stage-1 cache entry (no `.stage1-ok`/`tools.sha256`), so `stage1-llvm-bin.sh` refuses it
(`stage1-llvm-bin.sh:29-44`). Run the gates one by one.

Commands I ran (from `the repository root`, **without** sourcing `env.sh`, with
`S=/tmp/claude-0/s/158806692692/scratchpad`), all exit 0 against the working tree as it was
at that moment:

| Command | Result |
|---|---|
| `Tools/ci/check-host-tools.sh` | `host tool gate OK: 319 files scanned`, exit 0, 4.9 s |
| `TMPDIR=$S/tmp Tools/ci/check-layout.sh` | `layout gate: OK`, exit 0, 2.6 s |
| `Tools/ci/check-commit-subjects.sh origin/darwin-clean..HEAD` | `holds no commit to check`, exit 0 |
| `Tools/ci/check-xnu-pristine.sh` | `Kernel/xnu is clean and matches VENDORS tree d789f639...`, exit 0 |
| `BUILD_DIR=$S/gates Tools/ci/check-spdx.sh` | `SPDX gate: OK`, exit 0, 10.5 s |
| `Tools/ci/check-format.sh` | `format gate: OK`, exit 0, 2.6 s |
| `bash -n` + `shellcheck` over the `gates.sh:78-81` glob list | both exit 0, 10.9 s |
| `BUILD_DIR=$S/gates TMPDIR=$S/tmp bash Tests/gates/planted.sh` | `planted gate tests: 134 passed, 0 failed, 0 notice`, exit 0, 29 s |

Notes:
- `check-format.sh` **fails after `source /home/user/toolchains/env.sh`**: I ran it that
  way and got `error: clang-format major 21, but Tools/ci/Containerfile pins 18`. Run it in
  a shell where `clang-format` resolves to `/usr/bin/clang-format`, or prepend a directory
  holding a `clang-format -> /usr/bin/clang-format-18` link. [I] The image's 18.x point
  release may differ from the local 18.1.3.
- SPDX, layout, format and host-tool gates read `git ls-files`: `git add` new files first
  or they are not checked (and a new directory is not seen by the layout gate).
- For implementers, use a fresh directory per run under `.scratch/` instead of the
  scratchpad, e.g. `S=$PWD/.scratch/gates/$(date +%Y%m%dT%H%M%S); mkdir -p "$S/tmp"`
  (AGENTS.md). Without `BUILD_DIR`, `check-spdx.sh` and `planted.sh` write under
  `build/`; `Tests/tools/run.sh` writes to `${TMPDIR:-/tmp}`.

Not verified here (commands as the scripts document them; heavier, or need the stage-1
tools on PATH via `source /home/user/toolchains/env.sh`):

- `Tools/ci/check-crate-licenses.sh` (runs `cargo tree --locked`; may need the network).
- `Tools/ci/check-vendored-licenses.sh` (bash >= 4; hashes every vendored licence file).
- `Tools/ci/check-corecrypto-contract.sh`, `Tools/ci/check-libcorecrypto-link.sh`,
  `Tools/ci/check-arch.sh` (compile with `clang`; `CC` selectable).
- `Tests/tools/run.sh` (compiles patchseries/mkfat/elf2pe/mkkernel with clang, runs
  `planted.sh`; expects `host tool tests: 241 passed, 0 failed`).
- `Tests/boot/{elf-parse,macho-parse,cmdline,acpi-mcfg,video,exit-boot}.sh` and the smokes
  (`BOOT_BUILD_DIR=$S/boot Tests/boot/smoke.sh`).
- forge: `cargo test --locked --manifest-path Tools/forge/Cargo.toml --target-dir $S/forge` and
  `cargo clippy --locked --manifest-path Tools/forge/Cargo.toml --target-dir $S/forge
  --all-targets -- -D warnings`; then
  `cargo build --locked --release --target x86_64-unknown-linux-musl ... --target-dir $S/forge`
  and `$S/forge/x86_64-unknown-linux-musl/release/forge test <names>`, `forge vendors check`,
  `forge audit license`.
- xnu floor (heavy; one is already running in the background):
  `FORGE=<forge> PATH=$(Tools/toolchain/buildtools.sh --print-bin):$PATH Kernel/make.sh x86_64
  .scratch/xnu-make/<new-run>` (`Docs/BUILDING.md:50`), then compare the 4th word of the
  last line with `Tools/ci/xnu-compile-floor.txt`.
- `Tools/ci/check-parity.sh` with `FORGE=<forge>`.

---

## 5. Stale or inconsistent items noticed (not fixed; read-only)

- `.mlai/CONVENTIONS.md:14` names `wp/w1-kernel-link` as the work branch and line 17 names
  `Docs/design/SYSTEM-DESIGN.md` as the layout of record; the gate reads `Docs/DESIGN.md`.
- `Kernel/Extensions/README.md` links `../patches/` and `../kext_tools/`, which moved
  (`Manifests/xnu/patches`, `Commands/kext_tools`).
- `Kernel/README.md` at HEAD still describes `Tools/xnuhook`; it is being rewritten in the
  working tree.
- `Docs/BUILDING.md:5-33` describes a CMake build that the tree does not have; only the
  "The kernel (xnu)" section (36-50) is current.
- `Tests/boot/t0/run.sh:20` looks for a macOS-hosted `LLVM-22.1.6-macOS-ARM64` toolchain
  first and falls back to PATH `clang`.
- `Tests/boot/smoke-macho-arm64.sh` is linted but run by no job.
- `ci.yml` PR bases still list `wave-2-t0-boot`; `wave-2d-boot` is not a push branch.
- ADR-09 and ADR-21 (kernel builds inside forge; doconf re-implemented in forge) are overtaken by
  ADR-60/62/69 without a "superseded" note on the old entries.

---

## 6. Do / Don't (one page)

**Do**
- Get the user's decision on commit identity and trailers before the first commit; the
  gate (ADR-29) rejects `Co-Authored-By:`, `Claude-Session:`, the words claude/anthropic
  and any author or committer other than `Tools/ci/commit-owner`.
- Write subjects as `scope: imperative change`, lowercase first letter, <= 72 characters;
  say why in the body; keep every commit in the range clean, not just the last.
- Open a PR into `darwin-clean` (or use a `wp/...` branch) to get CI at all.
- Put `SPDX-License-Identifier:` in line 1 or 2 of every new tracked file
  (`BSD-2-Clause` for ours; the patched file's licence for a patch).
- Make every xnu change a patch in `Manifests/xnu/patches` + a `series` line, with
  `# why:` and `# fate:`, exact line numbers and exact context (patchseries has no fuzz), blank
  context lines kept as a single space.
- Route every use of xnu's Makefiles through `Kernel/make.sh`; keep its last output line
  format; raise `Tools/ci/xnu-compile-floor.txt` in the commit that raises the count.
- Declare a new directory in `Tools/ci/layout.txt` and name it in `Docs/DESIGN.md` 3.2 in
  the same commit; give a `comp` its `Manifests/<name>/manifest.toml`.
- Format C/ObjC with clang-format **18** and Rust with rustfmt 1.97 before committing.
- Put new boot scripts in `Tests/boot/*.sh` / `Boot/*.sh` so they are linted, or extend
  both glob lists in `gates.sh`.
- Add a planted case with every new gate rule or exemption; update counted `expect` lines.
- Update `Docs/STATUS.md` in the same commit as the code (next GAP-71, BUG-35) and add an
  ADR for each decision (next ADR-73, after the uncommitted ADR-72).
- Build and test into a fresh `.scratch/<what>/<run>` each time; quote command and exit
  status when reporting a pass.
- Run locally before pushing: `check-host-tools.sh`, `check-spdx.sh`, `check-format.sh`,
  `check-layout.sh`, `check-xnu-pristine.sh`, `check-commit-subjects.sh
  origin/darwin-clean..HEAD`, shellcheck on the glob list, `Tests/gates/planted.sh`.

**Don't**
- Don't edit, add or leave any file under `Kernel/xnu` (or any VENDORS path), including
  untracked or ignored build output.
- Don't call `make` anywhere but `Kernel/make.sh`; don't call `sed`, `awk`, `perl`,
  `python3`, `cmake`, `patch`, `ld`, `ar`, `nm`, `as`, `strip`, `objdump`, `objcopy`,
  `gcc`/`cc`, `bison`/`yacc`, `flex`, `m4`, `apt-get` from any script, workflow, Makefile,
  Rust `Command::new` or `test.toml`. Use bash builtins, `llvm-*`, `ld64.lld`, `byacc`,
  `jq`, coreutils.
- Don't write the bare words `make`, `ld`, `ar`, `cc`, `nm`, `patch`, `cpp`, `gcc`, `m4`,
  `yacc`, `bison`, `gdb`, `objdump`, `objcopy`, `readelf`, `ranlib`, `libtool` as a
  whitespace-separated word on a non-comment line of a script or workflow, even in an echo
  string or a trailing comment.
- Don't touch `Tools/toolchain/{stage1.sh,fetch-pruned.sh,host-tool.sh}`,
  `Tools/toolchain/llvm/{_PROVENANCE,fetch.sh,build.sh,host-triple.cmake,hash-tools.sh,key.sh}`
  or the `llvm-project` `prune` list in `VENDORS` (hours of LLVM rebuild), and avoid
  `Tools/ci/Containerfile` / `.github/actions/ci-image/**` unless a package is truly
  needed.
- Don't commit binaries, generated files, GPL/LGPL/AGPL/MPL text or code, Apple SDK
  headers or `.tbd`s, Apple or PureDarwin/NeoDarwin corecrypto, or anything derived from
  closed Apple code or disassembly.
- Don't stub: no function that returns success without doing the work; mark unfinished
  components `state = "incomplete"` and return real errors.
- Don't lower the compile floor, weaken an assertion, delete a STATUS/DECISIONS entry or
  renumber GAP/BUG/ADR ids.
- Don't add forge subcommands, flags or manifest keys without an ADR (ADR-50 freeze).
- Don't use `rm`, `clean` targets or `>` onto existing files in build/test/check commands,
  and don't reuse `build/` or `Tools/forge/target/` from an earlier run.
- Don't mention AI tools, models or how a change was produced in any commit message.
