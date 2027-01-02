<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Status

Where the code stands against [SYSTEM-DESIGN.md](design/archive/SYSTEM-DESIGN.md), subsystem by
subsystem. This is the only document that records status; update it in the same commit
as the code it describes. Gaps are numbered GAP-01 onward and bugs BUG-01 onward; the
numbers are permanent, and a closed item is marked closed, not deleted.

This repository starts from one commit. Commit hashes, branch names, pull requests and CI
run numbers below that predate it belong to an earlier repository and do not resolve here.

## Summary

Every area score below was given on 2026-11-28 by a reviewer agent that did not write
the code it scored, against the section 2.7 gate (correctness, tests, design fit,
readability, hygiene, 0–2 each; 8/10 to pass, no criterion at 0). Earlier scores in
this file were given by the agents that wrote the code; they are withdrawn. The
`Boot/loader` score of 6/10, for example, followed a 2/10 with no change under `Boot/`.

Those area scores predate the W0 lanes. Each lane merged into `darwin-clean` after its
own independent review, scored in its merge commit (`git log --first-parent
a13f04b593..34ea9f80bd`): `wp/forge-s01b` 9/10 (`f03e62249e`), `wp/mig-w0` 9/10 on its
last pass (`e32a416fb1`), `wp/forge-hook-tools` 10/10 (`7435f6e6a9`), `wp/boot-w0` 10/10
for the W0 scope (`7cbbcd3c28`), `wp/xnuhook-w0` 10/10 (`7a4783866b`), `wp/probes-w0`
10/10 (`e5736d8461`), `wp/stage1-b1` 10/10 (`028c8a4b25`), `wp/hygiene-w0` 9/10
(`ad335f6fc7`) and `wp/forge-positive` 9/10 (`34ea9f80bd`). A lane score is not an area
score: every area was re-scored at the final W0 commit (`73cf101e40`) by an
independent reviewer agent that did not write it, and each row below gives that
score, the commit it was taken at and what the review found.

The tree builds Mach-O for x86_64 and arm64 with the macOS 26.5 target, and `forge build`
asserts the S02 Mach-O contract after every link; `libhello` links as `MH_DYLIB`; both
stage-1 components build and `--verify` reproduces them; and CI runs every section 5.6
gate that has something to check, the 14 S01 negative cases and the four boot smokes
inside the pinned gate image, building with the stage-1 clang. The evidence is
`darwin-clean`'s own CI at the hygiene lane's merge, `ad335f6fc7` (which closed
GAP-57 and GAP-58 under ADR-37):
CI run 46330253714
passed all three jobs (`forge negative tests: 14 passed, 0 failed`, `vendors gate OK: 2
vendored trees match their pins; 5 _PROVENANCE files match VENDORS`, `all gates
passed`, four smokes "hand-off validated"), and `stage1-buildtools`
CI run 46330253707
passed. The merge before it, `028c8a4b25`, passed `ci` on its second attempt
CI run 46318026012
once its LLVM entry was saved (GAP-64).

`wp/forge-positive` then merged as `34ea9f80bd`: the four S01 positive cases
(`same-layer-acyclic`, `header-edit`, `unselected-target`, `upward-link`) and the
`positive-schema` fixture run under `forge test`, which closes WP0.1 and WP0.3. Its
evidence is the lane's own gate run, recorded in the merge commit: `Tools/ci/gates.sh`
in the gates image against stage-1 LLVM `76b9aace…` at `a708108834` printed `test: 10
passed, 0 failed, 0 skipped`, `forge negative tests: 14 passed, 0 failed` and `all gates
passed`, exit 0. `darwin-clean`'s own `ci` is green at `438d9aed45`, which contains
`34ea9f80bd`: CI run 46390626161 printed
`test: 10 passed, 0 failed, 0 skipped`, `forge negative tests: 14 passed, 0 failed` and
`all gates passed` (job 142154593510), and ran the four boot smokes (job 142154592868).
Earlier attempts of that run and of the `34ea9f80bd` run failed while building the
image on `snapshot.ubuntu.com` and `archive.ubuntu.com` outages, before any gate ran.
`darwin-clean` is now the default branch (GAP-64), so the weekly stage-1 verify
is scheduled there. Before it fired, the same verify was started by hand on
`darwin-clean` at `438d9aed45` (workflow_dispatch runs `--verify` like the schedule) and
printed `stage1 verify OK: 76b9aace…`:
CI run 46511899381.
GAP-64 is closed.

W0 is closed: every W0 area was re-scored at `73cf101e40` by an independent reviewer
agent, all six are at 8/10 or better, and the criteria table at the end records what
each row rests on. WP0.10 closed with the owner's M3 Mac run (`438d9aed45`), and the
upward-link half of S01 done-when 4 moved to W1 by ADR-38 (GAP-66).

| Area | Score | Reviewed by | Verdict |
|---|---|---|---|
| `Tools/forge` (WP0.1–WP0.3) | 9/10 at `ba6747f1df`, re-scored at the final W0 commit; nothing under `Tools/forge` changed before `73cf101e40`, where its 159 tests and clippy pass | independent reviewer agent | what that review found missing has landed (lane A, `f03e62249e`): the Mach-O assertion runs inside `forge build` (`E-FORMAT`, `Tools/forge/src/macho.rs`), hooks run under contract v1 (`E-HOOK-DETERMINISM`), the S01 flag table with per-target `flags`, `source_root`, `forge build xnu`, `forge build sdk` (`E-NOT-BUILT S03`) and `forge vendors import`, and the `elf-output` and `hook-nondeterministic` cases (14 negative cases); then (`wp/forge-positive`, `34ea9f80bd`) the four S01 positive cases and a running `positive-schema`, which close WP0.1 and WP0.3, with four forge bugs they found fixed; then (`wp/forge-w0-close`) staging into the per-build sysroot as producers finish, each dependent reading only its declared deps' `sysroot/<name>/`, `forge test forge-negative`, a test of `forge graph --reverse` and `E-SCHEMA` for a newline in a ninja path; then (`wp/w0-closeout`) the 8/10 review's findings: `E-SCHEMA` for a link with nothing to link (the `empty-link` case, 15 negative cases), an unbuilt source extension or a literal source pattern that names no file, bundle keys on a non-bundle kind; `forge graph` judges manifest licences; `test.toml` takes only schema keys and unique names, `expect` is a whole output line and a failed test shows its last 40 lines; then (`wp/w0-closeout-r2`) the 9/10 review's findings: `cargo` only on a host-tool and dylib versions in ld64's X[.Y[.Z]] form (`E-SCHEMA`), an upward link only to a component that depends on this one (`E-DEP-UPWARD`), an executable without `__start` named `E-ENTRY` (GAP-07), `forge sdk` and the tests delete nothing and the Tests/forge scripts honour `BUILD_DIR` (18 negative cases); still open: upward links, moved to W1 by ADR-38 (GAP-66, WP1.4a), and in GAP-65 `forge image` beyond its unit tests and the riscv64-uefi link, neither a W0 criterion |
| Stage-1 bootstrap (WP0.4) | 9/10 at `73cf101e40` (re-scored after the four earlier defects were fixed); its one deduction, a dead CA delete path and a stale CA comment in `Tools/ci/Containerfile`, is fixed at `HEAD` | independent reviewer agent | what that review found missing has landed (lane B, `028c8a4b25`): LLVM with libclang and `llvm-readtapi` builds and `--verify` reproduces it inside the stage0 image (GAP-61), CI builds with the cached stage 1 in a gates image without binutils (GAP-40), forge is a static musl binary (GAP-08), and the stage-1 tools have manifests (GAP-62, partly); `darwin-clean` is now the default branch, so the weekly verify is scheduled there, first run, started by hand, printed `stage1 verify OK: 76b9aace…` (run 46511899381, GAP-64 closed); since `wp/stage1-w0-close` (GAP-67) the key is `0c80528c…`, built from the pruned llvm-project and reproduced by its verify, which printed `stage1 verify OK: 0c80528c…` (run 46579789970, job 142440893302) |
| `Boot/loader` (WP0.9) | 8/10 at `a7b59b30ac`; `Tools/boot/*` scripts and the loader's parse tests unchanged since, and `Tests/boot/*` re-ran green at `73cf101e40` | independent reviewer agent | the W0 items of that review are closed (lane C, `7cbbcd3c28`): BUG-02 for x86_64, BUG-03, BUG-04, BUG-13, BUG-24 and BUG-30, a high-half `LC_UNIXTHREAD` test kernel (ADR-34), and `Boot/` inside the format gate; W1 work, not W0: device tree, `Revision` 1, `SetVirtualAddressMap` (BUG-05, BUG-25), the arm64 hand-off and Mach-O base (BUG-02 arm64, BUG-06) and the firmware IDT window (BUG-03) |
| `Tools/mig` | 8/10 at `ba6747f1df` (re-scored; BUG-34 is not a W0 blocker) | independent reviewer agent | after 6/10 at `aba318d45b`, lane D landed the golden-output test, the `-arch` fix (BUG-32), `mig -MD` in bash (BUG-33), migcom under `-Werror`, the lexer in `scanner/` and the deployment version from `Tools/forge/deployment-version` (`e32a416fb1`); the 7/10 review's findings are fixed on `wp/mig-w0-close`: `forge test mig` runs the goldens of `Tests/fixtures/mig/*.defs`, which use every scanner keyword, and requires an empty stderr; the scanner is `APSL-1.0` as a port of `lexxer.l` and `_PROVENANCE` names what is pruned (ADR-39); `build.sh` deletes nothing; then (`wp/w0-closeout`, `wp/w0-closeout-r2`) the scanner reads `#` lines as `lexxer.l` does, the mach shims keep their Apple and CMU notices, and patch 07 stops an inherited `target` or other option variable from acting as an option; open: BUG-34 (cause found, in vendored migcom) |
| `Tools/xnuhook` (parser step) | 8/10 at `ba6747f1df`, blocker fixed at `73cf101e40` (the plan makes its output directories; the new test replays every edge on a fresh tree) | independent reviewer agent | forge runs the hook for both arches and the pruned list is read from `VENDORS` (lane E, `7a4783866b`); what the 8/10 review found is fixed on `wp/xnuhook-w0-close`: the grammars' post-steps are plan edges, the VENDORS lookup is tested against forge's cases, errors carry codes, tests write no shared path and the gates' cargo output goes under `build/`; compiling the parser output is W1 work (`Tools/xnuhook/README.md` lists each blocker); then (`wp/w0-closeout`, `wp/w0-closeout-r2`) the hook refuses a `config` or `board` forge never sends and a post-step that replaces nothing, resolves the request path before reading the tree root from it, and its unit tests write under the cargo target directory |
| CI and gates | 8/10 at `ba6747f1df`; the one hygiene item it named (`e5153166d3`'s 95-character subject) is still open, and the crate-licence gate now runs as a non-root user (`0410ea5a24`) | independent reviewer agent | every gate runs inside the pinned image and builds with the stage-1 clang (GAP-40); the host-tool gate judges every command position and absolute path against the full 2.2 deny list, proved by planted forms and an independent name list (GAP-10); the commit gate also enforces the commit identity rule of 2.7 and says when a range is empty, and since ADR-58 it judges a merge by the commits it brings rather than by the merge commit's own subject and identity, so a web-UI merge on `darwin-clean` no longer fails it; each gate and smoke runs once per push (the boot job owns the QEMU smokes); a push that changes an LLVM input fails ci until stage1-llvm saves the new entry, and ci then runs again for that commit by itself (workflow_run; not yet observed firing); the workflows and the CI image action pin their actions by commit; the S01 negative list is complete (GAP-65); GAP-64's owner action is done (`darwin-clean` is the default branch), and its weekly verify is scheduled, first run, started by hand, printed `stage1 verify OK: 76b9aace…` (run 46511899381, GAP-64 closed) |
| FreeBSDPort | — | — | removed from the tree (WP0.0); rewrite under S11 (BUG-11, BUG-19, GAP-24) |
| IOUSBFamily reconstruction | — | — | deleted (WP0.0); native stack in S10 (GAP-42, GAP-43) |
| XHCIPort | — | — | removed from the tree (WP0.0); rewrite when S10 starts (BUG-17, GAP-48) |
| AHCIPort | — | — | removed from the tree (WP0.0); rewrite when S10 starts (GAP-48) |
| AppleAPIC | — | — | removed from the tree (WP0.0); re-vendor, then patch (BUG-20) |
| ApplePS2Controller | — | — | removed from the tree (WP0.0); re-vendor controller, rewrite keyboard files (GAP-45) |
| IOACPIFamily (PureDarwin edits) | — | — | removed from the tree (WP0.0); re-vendor, then patch (BUG-14, GAP-47) |
| hfs | — | — | removed from the tree (WP0.0); re-vendor from the tagged release (GAP-44) |

An earlier W0 wave report claimed WP0.1–WP0.4 and WP0.9 as delivered before they met
their "Done when". The W0 lanes above finished them; each work package's state is in
the criteria table at the end of this file, and each was re-scored at the final W0
commit (`73cf101e40`) before it counted as passed.

Both arm64 and x86_64 are primary (ADR-19). No Darwin program has run (GAP-07), the
x86_64 and arm64 (VIRTBOARD, Wave 2 lane A) kernels link and `Kernel/make.sh` exits 0
with no undefined symbols, and nothing above the kernel exists yet. Tiers T0–T5 are all open.

What exists, and whether it is a real implementation:

- `Tools/forge/` — real Rust with unit tests run by `cargo test` in CI, built as a static
  musl binary for the gates; implements the S01 commands, the S01 flag table and the
  S02 Mach-O assertion (`Tools/forge/src/macho.rs`); the build hook contract was removed
  on 2026-12-17 (ADR-72); what S01 still lacks is in GAP-65 and GAP-66.
- `Tools/toolchain/` — the two stage-1 components, LLVM (with libclang and
  `llvm-readtapi`) and the build tools, each with its own cache key and a
  rebuild-and-compare `--verify` (GAP-55, GAP-61); `llvm`, `byacc` and `unifdef` have
  manifests naming their recipes (ADR-36, GAP-62).
- `Kernel/make.sh` — builds xnu with its own Makefiles under GNU make, with the
  stage-1 clang, byacc, mig, `config` and the build tools' FreeBSD sed and one true
  awk (ADR-60, ADR-69). The gates run it for x86_64 and arm64 and hold the number of
  translation units compiled to `Tools/ci/xnu-compile-floor.txt`; x86_64 links with no
  undefined symbols and `Kernel/make.sh` exits 0 (GAP-15 closed), and arm64 does not
  link yet. The hand-made
  plan (`Tools/xnuhook`, forge's `make`, `configure`, `hdrs`) is retired (ADR-62).
- `Boot/loader/` — real UEFI code that boots ELF test kernels on three architectures
  and a high-half `LC_UNIXTHREAD` Mach-O test kernel on x86_64 with the 32-bit
  hand-off; the XNU hand-off proper (device tree, `Revision` 1, arm64) is W1 work
  (BUG-05, BUG-06, BUG-25).
- `Boot/mkfat/`, `Boot/elf2pe/`, `Tools/mig/patchseries.c` — real, with unit tests, built as
  stage-1 tools. `Boot/mkkernel/` moves the x86_64 test kernel to its image base after
  `ld64.lld` (ADR-34), with its refusals tested in `Tests/tools/run.sh`.
- `Tools/mig/` — Apple's migcom, pristine, with six patches, built with the stage-1
  byacc.
- `Tools/ci/` — the gates (`gates.sh`), the licence policy and the pinned gate image
  (`Containerfile`, targets `gates` and `stage0`); the Mach-O assertion is inside forge.
- `Tests/apps/hello`, `Tests/apps/hello-cli` — the smallest programs, linked to
  libSystem and to libhello; `Tests/boot/smoke-userland.sh` runs both (ADR-187).
- `Tests/probes/`, `Docs/spec/syscall/` — the spec room (WP0.10): a Mac runner, the
  request queue and seven system-call probes and specs; the probes ran on a Mac15,6
  (M3 Pro, macOS 26.3) and the specs cite them (WP0.10).
- The old tree — removed by WP0.0 (ADR-30, GAP-60); it is read only in history
  (`old:` paths, `git show 5112c72bc:<path>`).
- The Golden Gate framework lane (2026-12-10) — `Tools/forge/src/parity.rs` and
  `Tools/ci/check-parity.sh` (the parity ratchet: foundation supplies 331
  classes and 12 protocols against Apple's documented 637 and 142; supply may
  rise and may never shrink), `Tools/forge/src/sdkfw.rs` (framework bundles,
  `SDKSettings.json` and a `libSystem.tbd` derived from the seam header), and
  `build/sdk/graphyx-26.5.sdk`, which a sample outside the tree compiles and
  links against with `-framework Foundation -framework CoreGraphics`. The
  seam measurement: `libswiftCore.dylib` demands 261 libSystem symbols; the
  seam supplies 10. Owner decision (2026-12-10): every framework targets the
  26.5 surface, not a 10.15 floor; see
  [08-frameworks.md](design/archive/08-frameworks.md) §"Cut status".
- **Flattened components** (2026-12-16; ADR-71). No `upstream/` level is left: a
  component folder is the pinned project root, our metadata is in `Manifests/`, and
  the command-line projects are in `Commands/`. Older entries here name the paths of
  their date. [design/restructure-inventory.md](design/restructure-inventory.md) maps
  old paths to new ones.
- **Wave 0 restructure** (2026-12-13; ADR-47 to ADR-54). One design of record,
  [DESIGN.md](DESIGN.md); the 4.0 design, its chapters, roadmap, diagrams and the C
  framework prototypes moved to [design/archive/](design/archive/) (ADR-52 retires the
  prototypes and their gate). `Foundation/` is `Libraries/`, matching where `/usr/lib`
  content belongs. There is no `Vendor/`: the three adopted trees sit in their
  component's `upstream/` (`Frameworks/CoreFoundation`, `Frameworks/Foundation`,
  `Libraries/objc4`), and `VENDORS` pins each by tree id with no tag or commit claimed,
  since no upstream tag or commit publishes those tree ids (ADR-51). Nine target
  directories (`Kernel/Extensions`, `Kernel/IOKitUser`, `Kernel/kext_tools`,
  `PrivateFrameworks`, `Services`, `Applications`, `SDK`, `Toolchain`,
  `Tests/conformance`) hold a README each and `Tools/ci/layout.txt` lists the whole
  tree. Verified on the macOS arm64 host: `cargo test` in `Tools/forge` 225 passed,
  0 failed; the layout, format, SPDX, host-tool, architecture and parity gates exit 0,
  the parity gate reporting `OK (appkit foundation)` with AppKit supplying nothing and
  Foundation the 331 classes and 12 protocols its snapshot records; `check-quality.sh`
  scores 6/6 with compile p95 69 ms against a re-recorded baseline of 64 ms;
  `forge vendors check` passes, and `check-xnu-pristine.sh` passes since ADR-54 made it
  ignore the git-ignored `Kernel/xnu/.DS_Store` that Finder left behind. The two
  bash-4 gates (`check-vendored-licenses.sh`, `check-corecrypto-contract.sh`) refuse
  on this host by design, as CONVENTIONS.md records; `Tests/gates/planted.sh` scores
  111 passed, 1 failed, the failure being that same vendored-licence gate's planted
  case. Paths named in
  entries above are as written on their date; `Foundation/` is `Libraries/` now.

## Bugs

- **BUG-01** Closed. `Boot/loader/macho.c` read `LC_SEGMENT_64` fields at wrong offsets: vmaddr
  at 16 (should be 24), file offset from the vmsize field, file size from the file-offset
  field, memory size from the file-size field.
- **BUG-02** Closed for the parser, open only for arm64 bases: the entry point and
  `LC_MAIN` are corrected, the segment fields are read at their real offsets, and the
  header is checked before use — a non-`MH_EXECUTE` filetype, a segment whose `filesize`
  exceeds its `vmsize`, a 33rd segment and a `sizeofcmds` past the end are all refused;
  compiled against the pre-fix parser, three of those first six cases were accepted. The
  x86_64 rule is now S04's exactly: a segment below `0xffffff8000000000` or ending above
  4 GB physical is refused, the LC_UNIXTHREAD entry is read from `rip` only of an
  `x86_THREAD_STATE64` (flavor 4, count 42), and overlapping segments and an entry
  outside the file-backed part of every segment are refused. `Tests/boot/macho-parse.sh`
  runs fourteen cases at `ad335f6fc7` (`macho parse tests: 14 passed, 0 failed`,
  CI run 46330253714); when it ran thirteen,
  six of them failed against the parser at `a13f04b593`. Still
  open, W1 work (WP1.2): an arm64 Mach-O kernel has not been booted end to end; the
  parser's arm64 rule landed in `ea98bbcfeb` (BUG-06). Original report:
  `Boot/loader/macho.c` reads the x86 entry point from thread-state index 20 (`gs`)
  instead of 16 (`rip`); `LC_MAIN` is defined as `0x28` instead of `0x80000028` and its
  `entryoff` (a file offset) is used as a virtual address; no bounds checks on segment
  offsets and sizes; `macho_phys` hard-codes the x86 kernel base, which is wrong for
  arm64 kernels.
- BUG-03 Closed for W0; IDT window open (W1). The 64-to-32-bit hand-off now runs from a
  copy of `enter_kernel32` on an `EfiLoaderCode` page the loader allocates below 4 GB
  (`AllocateMaxAddress`). In compatibility mode it clears `CR4.PCIDE`, turns paging off,
  clears `EFER.LME`, then `CR4.PAE` and `CR4.LA57`, loads the flat data selectors (S04
  step 5) and jumps to the entry with `eax` = `boot_args`. The x86_64 test kernel saves
  CR0, CR4 and EFER before touching them and panics if paging, `EFER.LME`, `CR4.PAE` or
  `CR4.PCIDE` was left on. Evidence: `Tests/boot/smoke-macho.sh` gives the guest 6 GB so
  that OVMF loads the loader at its preferred base, checks the loader's report
  (`LOADER image=0x0000000140000000 handoff32=0x000000007e1d8000`) and passes
  (CI run 46278431501, job "boot smokes"). It
  fails with the previous `handoff.S` and `main.c` (stops after `LOADER ebs-ok`), with
  the LME/PAE/PCIDE clearing removed (panic `entry-efer-lme-set`) and with only the PAE
  clearing removed (panic `entry-cr4-pae-or-pcide-set`). Not exercised: OVMF enters the
  loader with `CR4.PCIDE` and `CR4.LA57` clear, so their clearing is run but never
  changes anything in a smoke. IDT window open (W1): the IDTR still points at the
  firmware's 64-bit IDT from `cli` to the kernel's own IDT, so an NMI in that window
  would fault. Original report: after the 64→32 switch it jumped to `eax`, which held
  the `boot_args` address, not the kernel entry; data segments were not reloaded;
  `EFER.LME` and `CR4.PAE` stayed set and the trampoline ran wherever the image was.
- BUG-04 Closed. `leave_boot_services()` (`Boot/loader/memmap.c`) reads the map
  straight into the below-4 GB buffer `boot_args` points at, sized with slack; before
  the first `ExitBootServices` a map that does not fit is regrown, after it the loop
  only calls `GetMemoryMap` and retries, a map that no longer fits is reported, and once
  `ExitBootServices` has been called a failure halts instead of returning into the
  firmware. `Tests/boot/exit-boot.sh` (gate job) runs six cases against a scripted
  firmware; the previous loop, moved unchanged into the same signature, fails two (it
  allocates pool memory after a failed exit, and returns an error after a successful
  one). The test kernel now checks that the map covers `[kaddr, kaddr + ksize)` with
  loader memory (`bootargs-mmap-misses-kernel`; a loader that adds 256 MiB to `ksize`
  makes the Mach-O smoke fail with that reason). Original report: `Boot/loader/main.c`:
  the memory map in `boot_args` was captured before the final allocations; the map used
  for `ExitBootServices` never reached the kernel.
- **BUG-05** Closed. x86_64 hands over a complete device tree: /chosen boot-args and
  random-seed (EFI_RNG_PROTOCOL xor RDSEED xor RDRAND, refusal without a source),
  /chosen/memory-map DeviceTree {u32, u32}, /efi firmware-vendor/-revision/-abi,
  /efi/runtime-services table, /efi/configuration-table/<GUID>, /efi/platform
  FSBFrequency/TSCFrequency (measured, bound on serial)/InitialTSC; every boot_args field
  is set or zero for the reason in Docs/BootArgs.md. Proven by Tests/boot/handoff-units.sh
  and the x86_64-xnu probe of smoke-macho, smoke-kernelcache and smoke-xnu-handoff
  (CI boot job). arm64's tree (random-seed, memory-map) stays with BUG-06.
- **BUG-06** The arm64 loader path passes the x86 `boot_args` and leaves the MMU and
  caches on at hand-off. Closed for the `boot_args`: arm64 now gets its own layout
  (`fc8309b3ab`) filled with `physBase`, `virtBase`, `memSize`, `memSizeActual`,
  `topOfKernelData` and a virtual `deviceTreeP` (`ef9a22498e`), and
  `Tests/boot/smoke-arm64.sh` prints
  `TESTKERNEL fields=revision-version-physbase-memsize-topofkerneldata-dt-el1-mmuoff-cnt-fp`,
  exit 0.
  The hand-off itself is closed in `e4cf89329e`:
  `Boot/loader/main.c` cleans
  every loaded byte to the point of coherency and invalidates the I-cache
  (`arm64_flush`), `Boot/loader/handoff-arm64.S` drops from EL2 to EL1 when firmware
  starts it there and clears `SCTLR_EL1.M/C/I` before `br`, and the test kernel proves it
  rather than trusting the loader: it reads `CurrentEL` and `SCTLR_EL1` and panics
  `bootargs-not-el1` / `bootargs-mmu-or-caches-on` otherwise, then prints the
  `el1-mmuoff` fields. The EL2 path is complete since `9a5f8fa8e3` and
  `0dd754220f`: `Tests/boot/smoke-arm64.sh` boots the same kernel and image a second
  time under `-machine virt,virtualization=on` (`Boot/run-arm64.sh --el2`), which is
  the only way firmware starts at EL2, and `Boot/loader/handoff-arm64.S` now writes
  every register the `eret` depends on instead of inheriting it from firmware:
  `HCR_EL2` whole (`RW` only, so `E2H`, `TGE` and the trap bits are clear),
  `SCTLR_EL1` as its ARMv8.0 RES1-only value with `M`, `C` and `I` clear,
  `CNTHCTL_EL2` (`EL1PCTEN`|`EL1PCEN`) with `CNTVOFF_EL2` zero, `CPTR_EL2` RES1
  with `TFP` clear, `SP_EL1` from the current stack, and `CPACR_EL1.FPEN` on the
  EL1 path. The test kernel proves the result at EL1 rather than trusting the
  loader: it reads `CNTPCT_EL0` twice and requires it to move
  (`bootargs-cntpct-stuck`) and runs one FP instruction (`bootargs-fp-not-run`),
  reported as
  `TESTKERNEL fields=revision-version-physbase-memsize-topofkerneldata-dt-el1-mmuoff-cnt-fp`.
  Against the hand-off at `de6050ccc6` the EL2 boot stopped after `LOADER ebs-ok`
  with `Synchronous Exception at 0x000000007EA23B90`, and `Boot/expect-probe.sh`
  reported "not a passing boot (panic reason: none)"; with the fix both boots reach
  `probe-reached` (exit 0). The EL2 boot runs in the CI boot smokes job
  (`.github/workflows/ci.yml`), beside the EL1 one; CI run
  CI run 46953598813 on `8e7ecff644` is
  green, with `gates in the pinned image` success and `boot smokes in the pinned image
  (QEMU TCG)` success. Still open: an arm64 Mach-O
  kernel has not been booted end to end (the arm64 smoke boots an ELF test kernel).
  W1 work (WP1.2), outside the W0 scope of WP0.9.
- **BUG-07** Moot in the tree: `Kernel/port/arm64/` was removed with WP0.0, and the
  rule stands for its rewrite (S07). `Kernel/port/arm64/pmap.c` consisted of functions
  that ignored their arguments and returned success — stubs, which the design forbids.
- **BUG-08** Moot in the tree: `Kernel/build/` was removed with WP0.0; the W1 kernel
  build in `Tools/xnuhook` must not repeat it. `Kernel/build/driver/compile.sh` defined
  `__i386__` for x86_64, selecting 32-bit paths in XNU headers.
- **BUG-09** Closed. `Apps/hello` and `Apps/hello-cli` were both named `hello`;
  `forge` rejected duplicate names with `E-DUP-NAME`, so every `forge` command failed on
  the tree as committed. The tree now follows the section 3.2 layout: both programs
  live in `Tests/apps/`, each manifest carries its own name, and their layer is
  `test` per the section 3.2 layer table. `forge graph` and `forge build` pass on the
  moved tree.
- **BUG-10** Closed: `forge shell` spawns `$SHELL` (default `/bin/sh`) in the component
  directory with `CC`, `CFLAGS` and `BUILD_DIR` set to the real build root, and
  `--print` emits the same values as `export` lines for scripts. Original report:
  `forge shell` printed an environment bash rejects and pointed at a directory with no
  `build.ninja`.
- **BUG-11** `Kernel/Extensions/FreeBSDPort/shim` calls `ifnet_allocate_extended` with
  the wrong arguments for XNU's declaration.
- **BUG-12** Closed. `Boot/build.sh` named `loader/aarch64/efi-objlst.ld`, which does not
  exist, in a freshness test; harmless, but a dead reference.
- BUG-13 Closed. `enter_kernel32` computes every address from the page it is copied to,
  and its GDT base at run time, so `handoff.S` has no absolute 32-bit relocation:
  `llvm-objdump -r loader-handoff.obj` lists no relocation (before:
  `IMAGE_REL_AMD64_ADDR32 .text` and `IMAGE_REL_AMD64_ADDR64 gdt`), and
  `llvm-readobj-18 --coff-basereloc BOOTX64.EFI` shows two `DIR64` entries, the 64-bit
  pointers `main.c` holds to `enter_kernel32`, and no `HIGHLOW` (one before).
  `Boot/build.sh` fails if a loader object carries `IMAGE_REL_AMD64_ADDR32` (it does on
  the old `handoff.S`), and the Mach-O smoke boots a loader OVMF placed at `0x140000000`
  (CI run 46278431501). Original report:
  `Boot/loader/handoff.S` used absolute 32-bit relocations, so the loader worked only
  when the firmware placed it below 4 GB; nothing checked this.
- **BUG-14** `IOACPIFamily`: the two `evaluateObject` overloads call each other with no
  base case; the first `_STA` evaluation overflows the kernel stack.
- **BUG-15** Moot in the tree: `Kernel/port/riscv64/` was removed with WP0.0; it applies
  to the S08 rewrite. `Kernel/port/riscv64/trap.S` adjusted `sp` by 256 bytes on entry and
  did not restore it on every exit path; each trap leaked 256 bytes of stack.
- **BUG-16** Moot in the tree: `Kernel/port/arm64/` was removed with WP0.0. It
  referenced `arm64_exception_entry`, which nothing defined.
- **BUG-17** `XHCIPort::stop` frees ring and context memory before halting the
  controller; the controller can DMA into freed memory, and objects are used after
  release.
- **BUG-18** XHCIPort and AHCIPort call `IOMemoryMap::read32`, which does not
  exist in XNU's `IOMemoryMap`.
- **BUG-19** FreeBSDPort's `ticks` never advances, so every timeout in the shim either
  fires at once or never.
- **BUG-20** `AppleAPIC` (8259 path) calls `kprintf` on every interrupt.
- **BUG-21** FreeBSDPort calls `va_start` with its arguments reversed.
- BUG-22 Fixed: `Tools/toolchain/llvm/build.sh` runs `cmake -G Ninja` (generator names are
  case-sensitive); the `byacc` requirement is gone because the LLVM build never runs a
  parser generator; stripping uses the `llvm-strip` the build just produced instead of
  whatever is on `PATH`.
- BUG-23 Fixed: the stamp's pin lines come from `pin_summary` in
  `Tools/toolchain/stage1.sh`, which reads the `* Tag:` and `* Commit:` lines of
  `_PROVENANCE` in bash (no `sed`, GAP-63) and writes both.
- **BUG-24** Closed: the stack pointer is set to the top of `__stack` in all four start
  files. `Boot/testkernel/start-macho.S` now defines `STACK_SIZE` once and uses it
  both for `%rsp` and for the `.zerofill` that reserves the section, so the two cannot
  drift; the built Mach-O kernel's entry sets `%rsp` to `0x416000`, the end of the
  section (before the fix it was `0x406000`, its start), and `Tests/boot/smoke-macho.sh`
  passes. Original report: `start-macho.S` defined `stack_top` with
  `.zerofill __DATA,__stack,stack_top,…`, which names the section start, so `%rsp`
  started at `0x406000` and the stack grew down into `__TEXT`.
- **BUG-25** Closed. SetVirtualAddressMap is called once after ExitBootServices with
  VirtualStart inside a runtime window in ksize; efiRuntimeServices* and efiSystemTable
  describe it; the Mach-O test kernel calls GetTime/GetNextVariableName/GetVariable
  through it (Tests/boot/smoke-xnu-handoff.sh). The arena is now EfiLoaderData on x86_64
  too, and an XNU-entered kernel is staged and copied in after ExitBootServices,
  refused when the firmware keeps part of its range (ADR draft: staged placement).
- BUG-26 Closed. The boot smokes passed on any panic block, so a test kernel that
  panicked on bad `boot_args` was reported as a success: with the version check
  forced to fail, `Boot/run.sh` printed "structured panic block captured" and
  exited 0 on a log reading `PSTR bootargs-version-bad`. `Boot/expect-probe.sh`
  now requires exactly the lines `TESTKERNEL boot`, `TESTKERNEL handoff-ok`, one panic
  block and `PSTR probe-reached`, in that order, and all three runners use it;
  the same forced failure now exits 1. Twelve fake-log cases in
  `Tests/tools/run.sh` cover it (wrong reason, no hand-off, two panics,
  truncated, reversed, CRLF, firmware escapes). The ESP-path half did not hold
  for the current tree: `Boot/image.sh` writes `KERNEL.ELF` at the ESP root and
  the loader looks for `\kernel.elf` (`Boot/loader/main.c:217-218`), the same name on
  FAT, and every smoke reaches `TESTKERNEL handoff-ok`, which needs the loaded
  kernel. Evidence: all four smokes green under the new check in
  CI run 46135899021 (job "boot smokes
  (QEMU TCG)", each step printing "hand-off validated, deliberate probe panic
  captured").
- BUG-27 Closed. A manifest `name` must be one path component (no `/`, `\`, `..` or
  leading `.`), so it can no longer resolve outside `build/`; manifest discovery skips
  symbolic links; duplicate names are covered by a negative fixture. `kind` decides
  the output: `Foundation/libhello` (`kind = "dylib"`) links as `MH_DYLIB` and CI
  asserts it. No library code calls `process::exit` any more (`forge bootstrap` returned
  its usage error through `exit` until wp/gap55-small-tools); the remaining `exit`
  calls are in `main.rs`, the binary's own entry point.
- **BUG-28** `Kernel/Extensions/hfs/core/BTreeMiscOps.c:181-201` was edited in place to
  relax `VerifyHeader`, so corrupt B-tree headers are accepted.
- BUG-29 Closed. The stage-1 `ld64.lld` built from `swiftlang/llvm-project` at
  `swift-6.4.3-RELEASE` refused every Mach-O input, so stage 1 could not link a
  GRAPHYX target; fixed by ADR-31 (details under "Gap closure after P4"). This
  entry was also numbered BUG-28 until the numbers were made unique; BUG-28 is
  the hfs edit.
- **BUG-30** Closed: `Boot/testkernel/kernel.c` reads NumberOfPages at offset 24, where
  `Boot/loader/efi.h:37-44` puts it, and the x86_64 Mach-O smoke now prints
  `conventional_pages=0x0001d0f0` (it printed `0x00000000` when the field was read at
  offset 16). Original report: the kernel read a memory descriptor's NumberOfPages from
  bytes 16–23, which is `VirtualStart`; nothing checked the result.
- **BUG-31** Closed: `forge sdk` stages the path `ninja::output_path` returns, so
  `libhello` installs `libhello.dylib`, headers keep their nested path under
  `usr/include`, `exports.headers` is honoured and executables stay out of `usr/lib`;
  the sysroot moved to S01's `build/<target>/sysroot/`. Original report: `forge sdk`
  looked for `lib<name>.dylib`, so for component `libhello` it looked for
  `liblibhello.dylib` and installed no library (`Tools/forge/src/main.rs:430`;
  independent area review, `aba318d45b`).
- **BUG-32** Closed: `Tools/mig/patches/03-mig-sh-linux-port.patch` turns an explicit
  `-arch` into `--target=<arch>-graphyx-macosx<v>`, `<v>` being the line of
  `Tools/forge/deployment-version` that `Tools/mig/build.sh` writes into mig, and never
  passes Apple clang's `-arch` to Linux clang. `Tools/mig/tests/arch.sh` proves it with
  a `clang` that records its arguments: `mig -arch arm64` runs
  `--target=arm64-graphyx-macosx26.5`, with no `-arch` and no `x86_64` in the call; the
  pre-fix driver produced no target at all, so the check fails there. Original report:
  the patch dropped `-arch` from the preprocessor line and took the arch from `uname
  -m`, so `mig -arch arm64` on an x86_64 host silently generated host-arch stubs
  (independent area review, `aba318d45b`).
- **BUG-33** Closed: reviewed and merged in `e32a416fb1`; the merged tip `203a809ad1`
  passed CI run 46287233556 (gates job,
  "mig depfile test OK: -MD writes a rule per output, for long names and any directory,
  without sed"). `mig -MD` writes `<output>.d` beside each output it wrote, without sed.
  `Tools/mig/patches/04-mig-sh-depfile-without-sed.patch` passes `-MT` and `-MF` so
  clang writes the rule beside mig's temporary copy, joins clang's wrapped lines before
  it replaces the temporary target and source, spells names as clang does (a backslash
  becomes /), skips an output this run did not write (a stale file under a guessed
  default name), warns when it writes no rule, stops with an error when a rule cannot be
  written or when a `.defs` or output path has a backslash (clang would spell it as /,
  naming another file), does the same rewrite for the `MIG_TRACE_HEADERS` record, and no
  longer reuses the name of the `-target` array as a loop variable.
  `Tools/mig/tests/depfile.sh`, with a `sed` that fails first on PATH, covers two
  `.defs` files in one run, a 39-character basename, outputs in two directories (one
  with a blank), `$`, `#` and a blank in the `.defs` and output paths with a backslash
  in `TMPDIR`, every output on `/dev/null`, a stale file under the default header name,
  a rule that cannot be written, and a backslash in an output path; it compares the
  target and the `.defs` prerequisite with their make spelling, so it fails if `$` or
  `#` goes unescaped. `Tools/mig/patches/06-mig-sh-preprocessor-status.patch` makes mig
  fail when the preprocessor fails, which `Tools/mig/tests/arch.sh` checks with an
  `#error`; on `dad9175279` mig exited 0 there and with the backslash output path. On
  `29e2f7038c` the backslash case fails with `error: unexpected dependency rule from
  clang` and the stale header gets a rule. Long name, two directories, `/dev/null` and
  the unwritable rule fail on `b6e6333626`, whose patch rewrote the rule line by line
  and named it after all outputs joined by blanks: the long name leaves
  `/tmp/mig.cuCW2T/a_rather_long_interface_definition_name.52.c` as the first
  prerequisite, the header in `hdr dir/` gets no rule, `./.d` is written, and mig exits
  0 although `blocked.c.d` is a directory. Original report: mig.sh ran host sed, which
  SYSTEM-DESIGN 2.2 does not allow, and on Linux the rule it meant to rewrite was never
  where it looked, so `-MD` left `<name>.<pid>.d` naming a deleted temporary file in the
  caller's directory and wrote no rule for the stubs; review of `b6e6333626` found the
  wrapping, naming and `/dev/null` defects, and review of `29e2f7038c` the backslash and
  stale-default ones. Earlier CI at `db4d978218`:
  CI run 46278541384, gates job, "mig depfile
  test OK".
- **BUG-34** Open: migcom crashes (SIGSEGV) on a `PointerToIfNot` argument, as in
  `routine p(server : mach_port_t; in maybe : PointerToIfNot(foo_s, FOO_NONE));`, with
  the hand-written scanner and with one generated by flex from `lexxer.l`, so the fault
  is in migcom or its Linux build, not the scanner. Cause: a NULL dereference in the
  vendored migcom. A `-g -O0` build (`Tools/mig/build.sh --cflag -g --cflag -O0`) under
  gdb stops in `WriteCheckMsgSize` at `server.c:1012`, reading
  `arg->argCount->argInSegment` with `arg->argCount` NULL (`print arg->argCount` gives
  `0x0`, and `it->itElement` is NULL too), called from `WriteCheckRequest` at
  `server.c:2688`, from `WriteServer` and `main`. No XNU `.defs` file uses
  `PointerToIfNot`; `Tests/fixtures/mig/keywords.defs` leaves it out until it is fixed.
  Found while writing that fixture.
- **BUG-35** Open (kernel lane): stock `tsc_init` panics under TCG with Skylake-Client
  (no CPUID 15H); the `x86-cpu-vendor` patchseries now reads `/efi/platform` TSCFrequency
  and FSBFrequency and accepts AMD (ADR-82). It applies and the x86_64 tree compiles
  cleanly (1065 units, 0 failed) and links with `Kernel/make.sh` exit 0 (the libcc_kext
  duplicate symbols of GAP-15 are closed); `Tests/boot/smoke-xnu.sh` boots that kernel
  under QEMU TCG on Skylake-Client to the version banner and the platform probe, not
  past it yet. `Boot/run-xnu.sh`
  defaults to Skylake-Client for that reason;
  `--cpu Penryn` boots stock `tsc_init` with a time base at the wrong rate.
- **BUG-36** Closed (ADR-680): the XOR of CTR mode and that of GCM in `Kernel/libcc_kext` used SSE2
  in the kernel without saving it, so on x86_64 a program's ymm0 and ymm1 had other values after a
  `sendto` through IPsec with AES-GCM. `Tests/images/userland/vectors.c` fails on the kernel before
  the change; `Tests/boot/smoke-userland.sh` runs it on both architectures.

## Gaps by subsystem

**S01 build harness** — the entries below were written at `b1746b5ce`; where the code
has since changed, the entry says so and points at the evidence.
- GAP-01 Closed. forge emits Mach-O for `x86_64-graphyx` and `arm64-graphyx` with the
  ADR-03 triple `<arch>-graphyx-macosx26.5`, `-platform_version macos 26.5 26.5` and
  chained fixups, from the S01 flag table (`Tools/forge/src/flags.rs`, unit test
  `darwin_targets_use_the_adr03_triple_and_os_version`; the version is the one line of
  `Tools/forge/deployment-version`). `forge build` itself runs the S02 Mach-O assertion after
  every link (`Tools/forge/src/macho.rs`: magic, CPU, file type, `LC_BUILD_VERSION`
  platform macos, minos 26.5; `E-FORMAT` otherwise), which replaced the CI-only
  `Tools/ci` script. It emitted `--target=<arch>-apple-macos11` and
  `macos 11.0 11.0` until the first change, against ADR-01 and the S01 target table.
  A universal file is refused by its magic. Evidence: CI run 46278804779, gates job, step "forge build
  of the whole tree, which runs the S02 Mach-O assertion after every link", on both
  arches.
- GAP-02 Closed (see "Gap closure after P4").
- GAP-03 Closed (see "Gap closure after P4").
- GAP-04 Closed (see "Gap closure after P4").
- GAP-05 Closed. Every manifest table is `deny_unknown_fields`; `state` is checked
  against `working | incomplete | experimental` and `vendored` is parsed. The
  `unknown-key` case in `Tests/forge/negative/run.sh` fails with `E-UNKNOWN-KEY`.
- GAP-06 Closed. `forge graph --forbid` is live: `rejected_edges()` walks every manifest,
  prints each fenced internal edge as `component (layer) -> dep (layer)` and exits 1
  with `E-LAYER` after the whole list, and `Tests/forge/negative/run.sh` asserts the
  printed edge and the exit code.
- GAP-54 Closed (see "Gap closure after P4").
- GAP-65 Mostly closed; its negative-test part, the S01 list, is closed (18 cases, see
  below). Closed, with CI run 46278804779
  (gates job): `flags.rs` holds the S01 target
  table, `host` included, and every compile and link command, and the manifest's
  `[flags.<target>]` reach that target's edges;
  `sources` are read under `source_root` (a patched copy under
  `build/<target>/<name>/src/` when it points into a `VENDORS` tree with a series);
  `.defs` build through mig and `.y` through byacc, while `.iig` and `.swift` stop at
  `E-NOT-BUILT S10` and `S02`; Rust host tools build with `cargo build --locked
  --release` for target `host`; the S02 Mach-O assertion runs inside `forge build` after
  every link (`E-FORMAT`); hooks run under contract v1 with the determinism check
  (`E-HOOK-DETERMINISM`) and a `restat` generator edge, and `Kernel/manifest.toml`
  builds what the xnuhook plan holds, then exits `E-NOT-BUILT S05`; `forge build sdk`
  exits `E-NOT-BUILT S03`; `forge vendors import` works for whole and `subdirs` entries
  (unit tests against a local upstream); the gate exercises `forge graph <name>`, `forge shell`, `forge sdk` and
  `forge audit size`; `forge test` runs one test of each kind (`host-build`, `boot-smoke`,
  `host-tools`). The `elf-output` and `hook-nondeterministic` cases make
  `Tests/forge/negative/run.sh` 14 cases; both failed on the code before them. `empty-link`
  (`wp/w0-closeout`) and `upward-self`, `upward-unrelated` and `no-entry`
  (`wp/w0-closeout-r2`) make it 18, each failing on the code before it. Hook plans
  may write only under `out` (no `..`, no symlink on the way) and install only from
  `src` or `out`, each hook run must write its own `plan.json`, the request's tool paths are absolute, and a kext
  build stops at `E-NOT-BUILT S02` until stage 1 has Apple `ld64`. The patched copy is
  keyed on the `VENDORS` tree id, so an uncommitted edit under `Kernel/xnu` does not
  reach it. The deployment version is the one line of `Tools/forge/deployment-version`,
  which forge, `Tools/ci/gates.sh`, `Boot/build.sh` (for the Mach-O test kernel and its
  mkkernel fixtures in `Tests/tools/run.sh`) and mig read (`Tools/mig/build.sh` writes
  it into the installed mig, and `Tools/mig/tests/arch.sh` expects it); no copy of
  `26.5` is left in Boot or mig. The gate builds the whole tree for both arches and requires
  exit 3 with exactly one error, `E-NOT-BUILT S05` for xnu, after every other output
  passed the Mach-O assertion. Staging into `build/<target>/sysroot/` as producers
  finish is closed (`wp/forge-w0-close`): build.ninja has a `stage` edge per exported
  header and per built library or dylib, into `sysroot/<name>/usr/include/` and
  `sysroot/<name>/usr/lib/`; a dependent gets `-I` and `-L` for its declared deps'
  parts only, links the staged library and waits for the staged headers order-only;
  a header keeps its path under the sources less a leading `include/` (S01's
  `dispatch/**.h` stages `usr/include/dispatch/`); hook installs land in the hook
  component's part, and two edges for one staged path are `E-SCHEMA`; ninja copies
  with `forge stage`, which rewrites only changed bytes, under `restat`; a framework dep
  or a `.tbd` stub dep stops at `E-NOT-BUILT S03`, and any other non-library dep gives
  headers only; `forge shell` prints the same per-dep `-I` and `-L`; `forge sdk` merges the
  staged parts into `sysroot/usr/` for the SDK (S03), which no build reads; and the
  compile and link warnings about a missing `sysroot` are gone (forge creates it, and the
  shared `-I`/`-L sysroot/usr/...` are dropped). No edge writes a `.tbd` yet, so a
  stub producer stages nothing (GAP-66). The ninja and sdk unit tests and the
  extended `Tests/forge/header-edit` (libuser's depfile names
  `sysroot/libbase/usr/include/base.h`, and a real rebuild after the touch recompiles
  nothing of libuser) failed on the code before. `Tools/ci/gates.sh` in the gates
  image against stage-1 LLVM `76b9aace…` at `4913e6e9c5` printed `test result: ok.
  151 passed; 0 failed`, `ok   header-edit`, `ok   forge-negative`, `test: 11 passed, 0
  failed, 0 skipped`, `sdk: 1 headers and 1 libraries` and `all gates passed`, exit
  0, with no `no such sysroot directory` or `directory not found` warning in its log. Still open:
  the riscv64-uefi link (ld.lld plus `elf2pe`) in the flag table. It is not in
  S01's done-when or the section 6 W0 criteria: the riscv64 loader is built by
  `Boot/build.sh`. `forge image` builds a root image since ADR-187.
  The 14 negative cases pass in the tree at `ad335f6fc7` (`forge negative tests: 14
  passed, 0 failed`, CI run 46330253714,
  gates job).
  Since 2026-12-17 (ADR-72) the hook contract this entry describes is removed: `hook`
  is an unknown manifest key (`E-UNKNOWN-KEY`), `E-HOOK-DETERMINISM` no longer exists,
  and `Tests/forge/negative/run.sh` is 18 cases without `hook-nondeterministic`.
  History: partly closed since the independent area review at `aba318d45b`. A clear
  violation now stops `forge graph` with its own code: `E-HOST-HEADER` for an include that
  only exists on the build host, `E-UNDECLARED-DEP` for a local header no declared
  dependency exports (`Tools/forge/src/scan.rs`), `E-NO-SPDX` for a source file without a
  licence header and `E-LICENSE` for an SPDX id outside the ADR-24 list
  (`Tools/forge/src/license.rs`), the latter two skipping trees `VENDORS` pins.
  `Tests/forge/negative/run.sh` is 12 cases and growing with each code: the cases for
  `host-header-leak`, `undeclared-include`, `missing-spdx`, `gpl-header`, `name-traversal`,
  `missing-license`, `layer-violation`, `same-layer-cycle`, `not-built` and `--forbid`
  failed first, so a check that silently passes cannot look green.
- S01 done-when 3 (no gap number; it was never filed): `forge build -t x86_64-graphyx libhello` and
  `-t arm64-graphyx` must produce `libhello.dylib` of file type `MH_DYLIB`.
  `Foundation/libhello` is now `kind = "dylib"` with install name
  `/usr/lib/libhello.dylib`, `hello-cli` links it, and `forge build` asserts `MH_DYLIB`
  on both arches itself (GAP-01; CI run 46278804779). libhello and hello-cli dropped `riscv64-graphyx`: a riscv64 dylib needs
  the Mach-O target of ADR-03. Also fixed: `forge build` checked `targets` on every
  manifest instead of the selected ones (S01); unit tests in `Tools/forge/src/main.rs`.
- GAP-66 Open, moved to W1 (ADR-38, WP1.4a). Upward links need Apple `ld64` or an
  `ld64.lld` that implements `-upward_library`, so S01 done-when 4 is half met. The
  stage-1 `ld64.lld` (LLD 21.1.6) prints "Option `-upward_library' is not yet implemented" and drops the
  library: a dylib that calls into it fails with "undefined symbol", and one that does
  not comes out without `LC_LOAD_UPWARD_DYLIB` yet passes the Mach-O assertion. `forge
  build` stops a Mach-O build that selects a component with `deps.upward` at
  `E-NOT-BUILT S02` citing this gap, and `Tests/forge/upward-link` fails once an `ld64` is
  on `PATH` so the refusal cannot outlive the linker. The link also needs the
  producer's `.tbd` staged in the per-build sysroot before it (S01, 2.6; GAP-65), since
  the producer itself depends on the dependent. The owner moved the upward-link half
  of S01 done-when 4 to W1 (ADR-38): WP1.4a is done only when the pair links on both
  arches with `LC_LOAD_UPWARD_DYLIB`, which needs the `.tbd` staging too.
- WP0.1 and WP0.3 closed; S01 done-when 4 closed for W0, its upward-link half moved to
  W1 (ADR-38, GAP-66). The four positive cases
  are in `Tests/forge/` and run under `forge test` in the gate, and `positive-schema` now runs
  too (WP0.1); the gates at `a708108834` print `test: 10 passed, 0 failed, 0 skipped`
  (merge `34ea9f80bd`). `same-layer-acyclic` links the `libbase` and `libuser` dylibs
  on both arches. `header-edit` passes: a touched `base.h` rebuilds exactly its two
  includers and the two dylib links after them; without forge's depfiles ninja rebuilds
  nothing.
  `unselected-target` found that an unknown target anywhere failed every build; forge now
  checks `targets` and `[flags.<target>]` for selected components only, and a build or
  graph of the whole tree selects every component, so a typo in any `targets` is
  `E-SCHEMA` there instead of a component silently left out. `upward-link` cannot link
  in W0 and stops at `E-NOT-BUILT S02` (GAP-66). Also fixed for
  WP0.3: a bundle with `info_plist` wrote a build.ninja ninja rejected, and a dylib
  without `exports.libs` was named `lib<name>.dylib` while dependents linked
  `<name>/<name>.a`.

**S02 toolchain**
- GAP-07 **closed** (ADR-187): `Tests/apps/hello`, `Tests/apps/hello-cli` and the programs of
  `Tests/images/userland` link to libSystem, enter at `main` and run on GRAPHYX
  (`Tests/boot/smoke-userland.sh`, x86_64 and arm64). What it was: no Darwin program
  existed. Until crt1 and libSystem did, forge linked every Darwin
  executable with `-e __start` (`flags.rs`), and a program that defines only `main`
  stops at `E-ENTRY` (the `no-entry` negative case). `Tests/apps/hello` and `Tests/apps/hello-cli` link
  as Mach-O for macOS 26.5, but they write and exit through Linux system calls (`syscall`
  1/60 on x86_64, `svc 0` 64/93 on arm64), so they are file-format fixtures for the
  Mach-O assertion and not Darwin programs. `libhello` makes no system call. The first
  Darwin program is the T0 program of W1. Since 2026-12-13 that program exists:
  `Tests/boot/t0` builds it for both targets with the stage-1 clang (`-static
  -nostdlib -e _start`), reads argv and envp off the initial stack, writes through
  trap 4 and exits 42, and its harness judges the artifact (16 checks: cputype,
  MH_EXECUTE, `NOUNDEFS`, no `LC_LOAD_DYLIB`, entry command, `svc #0x80` / `syscall`,
  the stack passed to `t0_main`). macOS refuses to execute a static Mach-O user
  binary, so running it still waits on the kernel link (GAP-12..GAP-16) and on the
  platform in `Docs/spec/QEMU-MINIMAL-PLATFORM.md`. T0 is a genuinely static Mach-O
  for both targets, linked with the stage-1 ld64 (`t0: 28 checks passed, 0 failed`);
  executing it is blocked on the kernel link (GAP-12..GAP-16).
- GAP-08 Partly closed. `rust-toolchain.toml` pins Rust 1.97.0 with rustfmt and clippy,
  and CI calls cargo with `--locked`. The gate image's rustup installs
  `x86_64-unknown-linux-musl`; `gates.sh` builds forge for it, fails unless file(1) reports
  a static executable, and runs every forge gate with that binary, and
  `stage1-buildtools.yml` runs it too
  (CI run 46297549152, job "gates in the
  pinned image": `static-pie linked`). A musl cross build links build scripts for the
  host without the `cfg(all())` rustflags, so `.cargo/config.toml` names clang as the
  linker of the two gnu host triples; the gate image has no `cc`. The gates at
  `ad335f6fc7` print `/src/Tools/forge/target/x86_64-unknown-linux-musl/release/forge: …
  static-pie linked`
  (CI run 46330253714). Moved to W1 (see
  "Moved to W1"): `stage1-llvm.yml` runs the gnu build of forge in the stage0 target,
  where a musl cross build would link its build scripts with clang-18's default
  linker, GNU ld (ADR-35); and the image has no `aarch64-unknown-linux-musl` (CI runs
  on x86_64 only).
- GAP-09 Closed. The audit walks the whole tree instead of only the manifested
  directories, every tracked `Cargo.lock` goes through
  `Tools/ci/check-crate-licenses.sh`, and `Tools/ci/check-vendored-licenses.sh`
  fingerprints every licence file and SPDX header inside the pinned vendored trees
  against `Tools/ci/vendored-licenses.txt`, so a GPL header, a new licence file or a
  rewritten licence text fails the gate while the pinned trees stay exempt from the
  our-own-files rules. A file is accepted when it carries an SPDX header, sits in a tree
  pinned by `VENDORS`, or is a generated or tool build output.
- GAP-10 Closed. The gate scans every tracked `*.sh`, `*.yml`, `*.rs` and `*.py` plus
  `Makefile`, `Makefile.*`, `CMakeLists.txt` and `Containerfile` at any depth — the
  literal pathspecs it used before match only the repository root, so no build file was
  ever scanned — and the `run` of every `Tests/**/test.toml`, which `forge test` hands to
  `sh -c`, read by `Tools/ci/testspec.sh` as TOML (literal strings included; a spec it
  cannot read stops the gate). A program counts in any command position: line start, a
  recipe line behind `@`, `+` or `-`, a YAML `run:` or `shell:`, after `;`, `&`, `|`,
  `$(`, a backtick, `<(` or `>(`, a case pattern's `)`, a subshell, group or function
  body, behind a wrapper and its options (`exec`, `eval`, `env`, `xargs`, `time`,
  `command`, `which`, `coproc`, `nohup`, `setsid`, `parallel`, `sudo -u nobody`, `doas`
  and the shell keywords that take a command), after find's `-exec` and inside a
  `sh -c` string; by basename, so `/usr/bin/sed` is `sed`, and behind a target triple,
  so `x86_64-linux-gnu-ld` is `ld`; a `#!` line is judged too. The deny list has the
  names SYSTEM-DESIGN.md 2.2 rules out, GNU binutils (`as`, `strip`, `size`, `strings`
  and the rest), `gmake`, `gsed`, `gawk`, `gpatch` and `grub-*`, beside `flex`, `lex`,
  `perl`, `sed` and `awk`; `busybox`, whose applets stand in for them; and the other
  names the gate and stage-0 images install for them (`mawk`, `nawk`, `perl5.38.2`,
  `perldoc`). In Rust, `Command::new("…")` is matched by basename, also when the string
  is on the next line, and so is the program a shell or wrapper runs through the
  `.arg`/`.args` chained to it (`Command::new("sh").arg("-c").arg("sed …")`,
  `Command::new("env").arg("sed")`); a ninja rule's `command =` line is a command line.
  In Python, `subprocess` and `os.system`-style calls, with or without the module name,
  with the list on the next line, and behind a shell or wrapper in the list. Known
  limits: what a variable holds is not followed, so `Command::new(<variable>)` and a
  Makefile's `$(SED)` name no program the gate can read; and a command split by a `\`
  line continuation is judged line by line, so a name alone before the `\` is missed.
  `apt-get` is allowed only in the gate image recipe and the stage-1 provisioning job, a
  `for … in` word list is data, and `cmake` and `python3` stay confined to the LLVM and
  Swift components. `Tests/gates/planted.sh` plants every form from
  `Tests/gates/host-tool-plants.txt`, each into its own copy of the fixture tree, and
  needs each planted line reported; it plants every name from a list of its own, not
  read from the gate, so dropping `perl` or `bison` from the gate fails the suite.
  Against the gates at `500b858054` the planted suite fails 21 cases; on this branch
  `bash Tests/gates/planted.sh` prints `planted gate tests: 108 passed, 0 failed`
  (exit 0).
  Original report: the host-tool gate scanned only some directories: it skipped `Tools/toolchain/`,
  `Kernel/build/` (gcc, `-lgcc`, `grub-file`), `Kernel/Extensions/**/*.sh`,
  `Tools/build.sh` and every Makefile; its deny list lacks `flex`, `grub`, `sed`, `awk`,
  `perl` and `apt-get`, and has no rule confining `cmake` and `python3` to the llvm and
  swift components. With the full list, 26 files fail. In Rust it catches only a bare
  `Command::new("x")` literal.
- GAP-56 Closed. Licence ids match exactly against the ADR-24 list (no bare `BSD`, no
  prefix match), case folded in ASCII only, and the expression is evaluated as SPDX
  (ADR-33). A GPL, LGPL, AGPL, MPL or CC BY-SA term refuses the expression whatever the
  operator, so `MIT OR GPL-2.0` fails like `GPL-2.0`; the spellings ADR-33 lists (`GPLv2`,
  `GPL_2.0`, `LGPLv2.1+`, `GNU-GPL-2.0`, `LicenseRef-GPL-2.0`) count as the family. Past
  that, AND needs every branch, OR needs one accepted branch (`Unlicense OR MIT`, memchr,
  is taken as MIT), WITH needs a listed exception, parentheses bind, and an expression
  that does not parse to its last token (`MIT SSPL-1.0`, `MIT or SSPL-1.0`, `MIT OR`) is
  refused whole; a newline separates tokens, as any ASCII space does. `Unlicense` and a
  bare `BSD` are gone from every list because SYSTEM-DESIGN.md 2.1 names neither. The list
  exists once, in `Tools/ci/licence-policy.txt`, which both readers parse the same strict
  way; the rule exists once per language, in `Tools/ci/licence-policy.sh` for the crate
  and vendored gates and in `license.rs` for `forge audit license` and forge's manifest and
  source checks. The forge unit test and `Tests/gates/planted.sh` carry the same expressions,
  which must agree. The vendored gate reads an SPDX header as `license.rs` does: to the
  end of the line, the tag in any case, and the same loop dropping whitespace (bash's
  `[[:space:]]` set), `*`, `/` and `-->` from the ends, so `MIT, GPL-2.0-only` is no
  longer recorded as `MIT`. cargo's progress lines and `(*)` marks no longer reach the
  verdict. A registry crate with no licence field fails by name instead of being skipped,
  a path crate is the only thing excused for carrying none, an untracked `Cargo.lock` or a
  listing that names no crate is an error rather than an empty pass, and APSL-1.0/1.1/1.2
  are accepted as ADR-22 accepts them. The format gate checks every C source we own (the
  vendored and generated trees are the only exclusions) and pins clang-format to the
  image's 18. Evidence: CI run
  CI run 46266915417 passed both jobs at
  `cf2350ec6b`, the reviewed tip merged in `09ccbd7985`, with `all gates passed`,
  `planted gate tests: 43 passed, 0 failed`, the crate licence gate over 38 crates and
  the vendored licence gate over 2 trees and 5 files. Review: 10/10 at `cf2350ec6b`.
  Original report: the license audit accepted `Unlicense`, matched license names by prefix (so
  `BSD-3-Clause OR GPL-2.0` passes) and lacks most ADR-24 licenses. The format gate skips
  `Boot/` though its message claims it, the GRAPHYX kexts, `Kernel/build` and `Tests`;
  clang-format is unpinned.
- GAP-55 Closed on CI evidence (owner decision: it closes only on a green run of
  `forge bootstrap` and `forge bootstrap --verify` in CI), in run 46135178066 of the
  `stage1.yml` workflow, since replaced by `stage1-llvm.yml` and
  `stage1-buildtools.yml`:
  CI run 46135178066
  - Job "forge bootstrap" ran `forge bootstrap` from a cold cache and built both
    components (LLVM in 1 h 40 min). Its save of the LLVM entry failed because
    run 46137001716 (same LLVM key) was saving it at the same time; that run's
    job 140954419109 built LLVM independently and saved the entry at 11:58.
  - Job "forge bootstrap --verify" restored that LLVM entry and this run's build-tools
    entry, refetched llvm-project at `llvmorg-21.1.6`, rebuilt the stage-1 LLVM
    tools into `.verify.3125` and printed `stage1 verify OK: d21131c5…` (clang
    21.1.6). Under `--verify`, `stage1.sh` prints that only when the rebuilt
    `tools.sha256` matches the recorded one, so two separate CI builds of LLVM
    produced the same hashes. The build tools printed "rebuild matches the
    recorded hashes".
  - The run is at `c0ef0d39b2`; `git diff c0ef0d39b2 9d8ea2e7ce --
    Tools/toolchain/stage1.sh Tools/toolchain/llvm` is empty, so the LLVM component
    it verified is the one in the tree. The build tools changed after that commit;
    as they are in the tree (only `VENDORS` differs among their inputs), bootstrap
    and `--verify` went green in stage1-buildtools run 46138089251.
  - `stage1-llvm.yml` completed in
    CI run 46185842859 (darwin-clean) and,
    with libclang and `llvm-readtapi`, in
    CI run 46279334994 (GAP-61).
  What its first report listed is done, with these checks:
  - `--verify` rebuilds into a scratch directory and diffs `tools.sha256` against
    the recorded list, for both components (`stage1.sh`, `buildtools.sh`); host-tool
    tests tamper with the recorded hashes and with an installed tool and expect a
    refusal.
  - The LLVM key covers the host cmake, ninja and clang versions (`llvm/key.sh`);
    `-ffile-prefix-map` is set; `llvm-objdump`, `llvm-lipo` and `dsymutil` are built
    (key `04c9139e…`, verified end to end, entry below).
  - byacc, unifdef, patchseries, mkfat, elf2pe, mig and migcom are a separate stage-1
    component, `Tools/toolchain/buildtools.sh`, with its own key: byacc and unifdef
    are fetched at their `VENDORS` pins and compiled with clang alone. Host-tool
    tests change each key's inputs and check that only that key moves. The forge gates
    job builds the component (or restores it from the cache) and puts its `bin` on
    PATH, and checks that `byacc`, `unifdef`, `patchseries` and `mig` resolve there;
    that step is what turned the red gates job green
    (CI run 46137001656, job "forge gates":
    the four gen-parsers cases that failed with "byacc is required" pass).
  - mig: `--regen-lexer` is gone, `patches/series` is the order the patches apply
    in, and the `fate:` lines use the section 2.5 values.
  - CI runs `forge bootstrap <component>` and `forge bootstrap --verify <component>` in
    `stage1-llvm.yml` and `stage1-buildtools.yml`, each cached under its own key.
  Split out of GAP-55: GAP-61, GAP-62, GAP-63, GAP-64; the musl and `.cargo/config.toml`
  items are under GAP-08.
- GAP-61 **closed**: the LLVM component now installs libclang (with its `clang-c`
  headers), `llvm-readtapi` and clang's resource headers, and `hash-tools.sh` lists
  `bin/llvm-readtapi` and `lib/libclang.so`. Run
  CI run 46279334994 built the entry from a
  cold cache in the stage0 image (key
  `384bd5bde8fb3713f478c307b2c5734c4597600926c6a5098b551878caa1da8d`, saved as
  `stage1-llvm-X64-384bd5bd…`); its verify job (job 141419068179) rebuilt it and printed
  `stage1 verify OK: 384bd5bd…` over the 16 listed files. The same rebuild links LLVM
  with lld and archives with llvm-ar rather than the host's GNU ld and ar, and makes lld
  the stage-1 clang's default linker. Passing `-fuse-ld=lld` to cmake's own link checks
  as well moved the key to
  `76b9aace97237a13478d5a86768d606f5e1e3b658993856e6f22b34742e7c698`: run
  CI run 46303103684 built it, and its verify
  job (CI run 46303103684)
  printed `stage1 verify OK: 76b9aace…`.
- GAP-62 Partly closed. `Tools/toolchain/{llvm,byacc,unifdef}/manifest.toml` exist:
  `kind = "host-tool"` with a `recipe` that names the script that builds them,
  `stage1.sh` and `buildtools.sh` (ADR-36); `forge build -t host <name>` runs the recipe,
  and the gates run `forge build -t host byacc unifdef`. `forge build -t host` without names
  leaves the recipes out and says so, since LLVM's needs the stage0 image; `forge
  bootstrap` checks in a unit test that it runs the scripts the manifests name; the
  gates print `== forge builds the stage-1 build tools from their manifests` and pass
  (CI run 46330253714). Moved to W1: patchseries,
  mkfat, elf2pe and mig are built by `buildtools.sh` without manifests of their own, and
  swift, ld64 and cctools (W1, W2) have none yet; ld64's landed with WP1.4a
  (`Tools/toolchain/ld64/manifest.toml`, `state = "incomplete"`).
- S02 done-when (b): `forge test toolchain` builds `Tests/fixtures/toolchain` (C,
  Objective-C, assembler) for both Darwin targets with the stage-1 clang and `ld64.lld`,
  and forge's Mach-O assertion passes after each link; `forge test byacc-grammars` runs the
  xnu hook plan for both targets and builds the two libkern parser edges alone,
  checking that byacc wrote them and that they are current with their grammars
  (ADR-59: the kernel's compile state belongs to the whole-tree gate). Compiling them
  is part of the S05 compile plan, and SETUP/config's `parser.c` waits for
  `Tools/config`; both are W1. Both tests
  run in the gates' `forge test` and pass in
  CI run 46303103785 (attempt 2, job "gates
  in the pinned image": `mach-o ok: toolchain-fixture/toolchain-fixture (MH_EXECUTE,
  X86_64)` and `(MH_EXECUTE, ARM64)`, `ok toolchain`, `ok byacc-grammars`).
- GAP-69: closed without vendoring. `MakeInc.def:1231` does name
  `-I$(SDKROOT)/usr/local/include/kernel` and `-I$(KDKROOT)/$(KPINCDIR)`, but
  neither of the two names this gap was opened for comes from that root:
  `thread_urgency_t` is in the tree at `osfmk/kern/sched_urgency.h:44`, inside
  `#if defined(MACH_KERNEL_PRIVATE) || SCHED_TEST_HARNESS` (:32), and osfmk's own
  template sets `-DMACH_KERNEL_PRIVATE` (`osfmk/conf/Makefile.template:19`)
  while libkern's sets only `-DLIBKERN_KERNEL_PRIVATE`
  (`libkern/conf/Makefile.template:19`) — so it is a per-component define, not a
  missing header. `CPMU_PMC_COUNT` appears only in
  `osfmk/arm64/cpc_arm64.h:48` and `cpc_arm64.c`, and both files are
  `optional config_cpu_counters` (`osfmk/conf/files.arm64:107-108`);
  `compile::sources` skips `optional` entries, so the kernel plan never compiles
  them and no value is needed. `<machine/types.h>` keeps resolving through
  `bsd/machine/types.h`. Decision: no KDK header set is vendored and no GRAPHYX
  header is invented; when osfmk compiles, its own template line supplies the
  define.
- GAP-68 Open until stage1-llvm builds and verifies the new key on
  `wp/stage1-w0-r2`. The fetched trees downloaded every blob at the pin and then
  `git rm`'d the pruned ones, so `git cat-file -p HEAD:config.guess` printed the GPL
  text from `.git`, and an existing checkout was edited in place. Now
  `Tools/toolchain/fetch-pruned.sh` fetches without blobs and checks out sparsely,
  so the pruned blobs never arrive and cannot be fetched later, and refuses a checkout
  that differs (ADR-41). The text scan also runs over `Kernel/xnu` and
  `Tools/mig/upstream` and across line breaks; it found
  `Kernel/xnu/bsd/crypto/doc/KernelCrypto.txt` (a GPL alternative for code the tree
  does not have; pruned) and byacc's `package/debian/copyright` (`License: GPL-3`;
  pruned with byacc's other files under licences the policy does not list). The new
  `Tests/tools/run.sh` fetch cases fail 10 times on the scripts at `500b858054` and
  not now; the new gate fails on `500b858054`'s `KernelCrypto.txt`, the old one
  passed it.
- GAP-67 **closed**: stage1-llvm run
  CI run 46579789970 built the new key on
  `wp/stage1-w0-close` (job 142411152673: `llvm fetch: ... pruned 4 paths`) and
  rebuilt and compared it (job 142440893302: `stage1 verify OK:
  0c80528c04b76efe53cd68806d5ad478eab06703ee4f8f22ab24a710fd2a953a`). llvm-project shipped `llvm/cmake/config.guess`
  (GPL-2.0-or-later with the Autoconf exception), and cmake ran it on every configure
  (`config-ix.cmake:528`); `LLVM_HOST_TRIPLE` alone does not stop that (the configure
  fails with `Failed to execute .../config.guess` once it is pruned). It is now under
  llvm-project's `prune` with three documents that hold GNU licence text
  (`_PROVENANCE` lists them and the scan of the whole tree); `llvm/fetch.sh` prunes as
  `buildtools/fetch.sh` does and refuses any other difference from the pin or any
  GNU-family text, `build.sh` passes the triple and `host-triple.cmake` answers
  `get_host_triple`, and `check-vendored-licenses.sh` scans every fetched tree present
  in the checkout (byacc and unifdef in the gates job; llvm-project in the stage1-llvm
  jobs through `fetch.sh`). `stage1.sh` and `llvm/fetch.sh` delete nothing now: builds,
  verifies and fetches go into new run directories and move into place; an entry
  without a complete build is refused and kept. The key hashes each host tool's bytes
  and the shared objects it loads, and `tools.sha256` covers clang's resource headers.
  `Tests/tools/run.sh` (`test_llvm_fetch`, `test_stage1_driver`, the key and hash-tools
  cases) fails 19 cases on the scripts at `aee9794c7e` and none now; `planted.sh` fails
  2 fetched-tree plants on the old gate.
- GAP-63 **closed**: `stage1.sh`, `llvm/key.sh`, `llvm/fetch.sh` and
  `buildtools/key.sh` read their pins and compute their keys in bash and coreutils
  alone — no `sed`, `awk`, `find` or `xargs` (`buildtools/key.sh` used `find` and
  `xargs` until `wp/stage1-w0-close`) — and the
  gate's exemption citing this gap is gone, so all three are scanned like any other
  script (43 files, exit 0). `byacc`, `unifdef`, `patchseries` and `mkfat` were already
  pin-clean. The cache key moved to `5dbf7a40b1` because those files are hashed inputs;
  job `stage1-key5dbf` builds and re-verifies the toolchain under the new key. Original
  report: the stage-1 scripts used host `sed`, `awk`, `find` and `xargs` to read pins
  and compute keys. None of their output ships, but section 2.2 lists GNU `sed` and
  `awk` as not allowed in build tooling.
- GAP-64 Closed. The weekly verify is scheduled on `darwin-clean`, and its first run,
  started by hand there at `438d9aed45`, rebuilt LLVM from source and printed
  `stage1 verify OK: 76b9aace97237a13478d5a86768d606f5e1e3b658993856e6f22b34742e7c698`
  (CI run 46511899381).
  GitHub
  runs scheduled workflows only on the default branch and serves a branch only its own
  caches and the default branch's. The default branch was `darwin`, which holds none of
  the stage-1 workflows or their inputs, so the weekly verify did not run, each branch
  built LLVM from a cold cache once (about 70 minutes, plus 70 for the verify), and the
  `ci` workflow failed on a branch without the entry until `stage1-llvm.yml` had saved
  it there. The owner has made `darwin-clean` the default branch: `gh api
  repos/<the earlier repository> --jq .default_branch` prints `darwin-clean`. The weekly
  schedules of `stage1-llvm.yml` (`cron: '17 3 * * 1'`) and `stage1-buildtools.yml`
  (`cron: '41 3 * * 1'`) therefore run on `darwin-clean`, and by the same rule a `wp/*`
  branch now reads `darwin-clean`'s cache entries. Neither schedule has fired yet (`gh api
  'repos/<the earlier repository>/actions/workflows/stage1-llvm.yml/runs?event=schedule'
  --jq .total_count` printed `0` for both when the verify was started by hand). The
  header comment of `stage1-llvm.yml` names `darwin-clean` as the default branch since
  the image-cache merge (`4abc2bd7dd`).
  History: `stage1-llvm.yml` runs inside the stage0 target of the gate image since
  CI run 46279334994 (S02 done-when a).
  Before the switch, `darwin-clean`'s own `ci` at `028c8a4b25` failed on the cache miss
  on its first attempt and passed on the second, after `darwin-clean`'s `stage1-llvm`
  build saved the key `76b9aace…` entry there
  (CI run 46318026012, attempt 2, job
  "stage-1 LLVM component", step "The LLVM component is cached" passed).
- GAP-70 Open, for the CI owner. `check-quality.sh` compile-p95 drifts against its
  recorded baseline: the baseline is 64 ms and the same five-file recipe measures
  84-97 ms on this host (best-of-3 for `Frameworks/CoreFoundation/src/CFString.c`
  alone is about 97 ms). Cause suspected, not proved: the macOS 26.5 component pins
  (`0c57a5b09a` Libsystem-1356 and the rest under `Frameworks/`, `Libraries/`) grew
  the headers those files compile against; the baseline was recorded before they
  landed. The gate still passes when the host is quiet, so this is drift, not a
  regression in the tree's code. Not re-recorded here: `Tools/ci/` (including
  `quality-baseline.txt`) is outside this work stream, so re-recording the baseline
  is the CI owner's call, after confirming the host is idle.
- GAP-11 Closed. The mig lexer is hand-written (`Tools/mig/scanner/lexxer.c`; it was in
  `Tools/mig/generated/`, a name that called it generated output; GAP-46),
  and `Tools/mig/build.sh` no longer installs anything: it takes byacc and patchseries
  from the stage-1 build tools and stops with "build the stage-1 tools" without
  them. CI builds mig and runs its smoke that way
  (CI run 46137001656, step "mig builds
  from the pinned tree plus its patches"). The smoke also fails now on a
  preprocessor error, which it used to pass over (`tests/trivial.defs` had a `#`
  SPDX line).

**S03 SDK** — GAP-29: not started. (`VENDORS` exists at the root and pins xnu; see
GAP-31.)

**S04 bootloader** — W0 (WP0.9): BUG-01, BUG-04, BUG-13, BUG-24 and BUG-30 are closed,
BUG-03 is closed for W0 (IDT window open, W1), and BUG-02 is closed for x86_64. The
x86_64 Mach-O test kernel is linked like XNU's: high half at `0xffffff8000200000`,
`LC_UNIXTHREAD` entry, no `__PAGEZERO` and no dyld commands, built by `Boot/build.sh`
through `Boot/mkkernel` because `ld64.lld` implements neither `-image_base` nor
`LC_UNIXTHREAD` (ADR-34); mkkernel's refusals are tested in `Tests/tools/run.sh`. The
kernel checks its entry state (paging, EFER.LME, CR4, and flat data selectors in the
loader's GDT, S04 step 5), that it runs in the high half and that the memory map
covers its pages. The re-score at `4abc2bd7dd` found wrapping range checks and no
overlap check in `elf.c`, a Mach-O command walk bounded by the file instead of
`sizeofcmds` with short `LC_SEGMENT_64` commands skipped, an unchecked `SetPosition()`
and an unclosed kernel file, ELF images above 4 GB truncated into `kaddr`, selectors the
test kernel reloaded before checking them, and test scripts that deleted their work
directory or built into `Boot/build`; all are fixed (lane Boot, `wp/boot-w0-close`).
`Tests/boot/elf-parse.sh` is new and in the gate job (its counts today are below); with
`handoff.S` skipping the selector loads, `smoke-macho.sh` fails with `entry-ds-not-flat-data`.
The review of `83196abc64` found the ELF entry compared as a virtual address with the
physical range and allowed in a gap or a zero-filled tail, the 4 GB limit applied to
arm64 and riscv64 ELF images, `ksize` 0 for an image spanning exactly 4 GB from 0, the
host boot tests tied to `build/`, and `Boot/build.sh` and the run scripts building
into `Boot/build` and truncating an existing log; all are fixed on the same branch.
`Tests/boot/elf-parse.sh` builds the test for x86_64, aarch64 and riscv64 rules.
The re-score of `aee9794c7e` (8/10) found parser checks no test exercised (the
Mach-O file range, cputype, LC_MAIN before `__TEXT` and `__PAGEZERO` skip; the ELF
32-segment cap, `phentsize`, `phnum` and `p_filesz > p_memsz`), the kernel copied
before `boot_args` could describe it, `efiSystemTable` truncated to 32 bits, a test
kernel that did not check `kaddr`, S04 naming a test-kernel path the loader does not
use, and no `Tests/boot/boot_args_layout.c`; all are fixed on `wp/boot-w0-final`.
Each new parser case fails with its check removed, except `ncmds`/`sizeofcmds` 0,
which the command walk refuses as well. `forge test boot-args-layout` checks the x86_64
`boot_args` against `pexpert/pexpert/i386/boot.h`; the arm64 layout is W1 (WP1.2).
The re-score of `500b858054` (8/10) found S04 describing a forge build and image flow
and a `dt.c` that do not exist yet, LC_MAIN accepted on x86_64 and an unreadable
LC_UNIXTHREAD skipped in favour of a later entry command, no `ET_EXEC` check, stale
test counts, `build.sh` relinking over an earlier run's outputs, the smokes creating
`build/` when `BOOT_BUILD_DIR` is set, and the arm64 and riscv64 backtraces naming the
function after each caller; all are fixed on `wp/boot-w0-r2`. S04 now states that
`Boot/build.sh` builds the loader today. `build.sh` builds into a fresh `build.XXXXXX`
inside `BOOT_BUILD_DIR` each run, so smokes can still share one; `symbolicate.sh`
looks up each return address at `addr - 1`, and the x86_64, arm64 and riscv64 smokes
require the frames `kmain probe_layer1 probe_layer2 probe_layer3`. Counts today:
`elf parse tests: 23 passed, 0 failed` for each architecture's rules, `macho parse
tests: 27 passed, 0 failed`, `exit boot services tests: 6 passed, 0 failed`.
The smokes and host tests build into a new directory under `build/` per run, or under
`BOOT_BUILD_DIR` when it is set, which can point at `.scratch/<what>/<run>` (AGENTS.md). The loader sources pass the format gate (clang-format 18, `Boot/`
included). CI builds the loader and runs the x86_64, Mach-O (6 GB guest, loader above 4
GB), arm64 and riscv64 smokes in the pinned gate image
(CI run 46278431501, job "boot smokes");
`Tests/boot/macho-parse.sh` and `Tests/boot/exit-boot.sh` run in the gate job. The tree
at `ad335f6fc7` passes the four smokes built with the stage-1 clang
(CI run 46330253714, job "boot smokes in the
pinned image": `smoke-macho: high-half LC_UNIXTHREAD kernel booted (LOADER
image=0x0000000140000000 …)`), so WP0.9's "Done when" holds; the lane merged at 10/10
(`7cbbcd3c28`), and the area waits for its re-score. Open, W1 work (WP1.1, WP1.2) and
listed under "Moved to W1": the device tree, `Revision` 1, the command line,
`SetVirtualAddressMap` and loader data inside `ksize` (BUG-05, BUG-25), the arm64
`boot_args`, MMU-off hand-off and Mach-O base (BUG-02 for arm64, BUG-06), and the
firmware IDT left loaded across the hand-off (BUG-03). The arm64 smoke uses
`cortex-a57`, which cannot run the VIRTBOARD target.

**S05 kernel build**
- GAP-12 Closed: `Kernel/build/` was removed with WP0.0; the kernel build outside
  `forge` no longer exists in the tree. Rebuilding it inside `forge` is the W1 kernel
  work (GAP-12's original scope moves to W1). Commit `0000cf5991` recreated
  `Kernel/build/` for `gen-parsers.sh`, against ADR-30; that script moved into
  `Tools/xnuhook` and the directory is gone again.
- GAP-13 Closed: the `Kernel/build/mig` copy was removed with WP0.0;
  `Tools/mig` (138) is the one the design keeps.
- GAP-14 Closed: `Kernel/xnu` is byte-identical to tag `xnu-12377.121.6`
  (tree `cba06fba7c`); the 11 hand edits were reverted, the 6 generated system-call
  tables and headers were deleted, and the 2 `CoreEntitlements/V2` forwarders amfi
  needs became `Kernel/patches/entitlements-v2-headers/0001-*.patch`. The mig copy's
  committed `parser.c` and `lexxer.c` were removed the same way. Pins live in
  `VENDORS`; `forge vendors check` fails CI on any drift (ADR-10).
- GAP-15, xnu links: partial. Kernel/make.sh drives xnu's own Makefiles to the kernel
  link with Apple ld64 957.1 (`--ld-path`, never the host linker; a guard refuses any link
  tool outside the toolchain caches or from GNU binutils), our setup programs
  (Tools/xnu-setup), compiler-rt kext builtins, libfirehose_kernel from
  apple-libdispatch-1542.100.32 and libcc_kext, BUILD_LTO=0. Every unit compiles (x86_64
  1065, arm64 1023; the 3 extra units are mockfs, selected through `FILESYS_BASE` and
  fixed for host clang by the `mockfs-in-filesys-base` patchseries series). x86_64: every
  unit compiles (0 failed, 1065 units), and ld64 links `kernel.unstripped` with no
  duplicate symbols and 0 undefined symbols (`link-facts.txt`: `headers-pass ok`,
  `NOUNDEFS`, 23162512 bytes, `.scratch/kernel/x86-lane0-3`); `Kernel/make.sh` then
  strips it to `kernel` and exits 0. The kernel PRNG
  `cckeckext_kprng_funcs`, GAP-kprng, is supplied by PR #20 at `173983959b`; the
  duplicate symbols between xnu and libcc_kext are closed under the owner request below.
  The 182 kernel-side DriverKit methods and 2 compiler-rt profile functions are resolved,
  and the 18 generated DriverKit headers compile in kernel mode. arm64 (Wave 2 lane A): the
  VMAPPLE link stopped on Apple's closed board archive `libVMAPPLE.os.RELEASE.a` (never
  used). The kernel is now the VIRTBOARD board (ADR-166..169): the classic pmap and arm64
  assembly compiled from the published tree supply what the archive held, the
  Apple-SoC/monitor-only KPIs are not exported on VIRTBOARD, and
  `Manifests/xnu/KernelSupport/VIRTBOARD` supplies 8 board functions and the
  `APPLY_TUNABLES` macro. Accounting of first-link.md Appendix B against the
  forge-08 link (`llvm-nm --defined-only`; the appendix's code block parses to 290
  distinct names, its heading says 291): 222 are defined in the kernel, 218 from
  xnu's published sources and 4 from the board archive (`ml_device_is_prod_fused`,
  `ml_enable_monitor`, `pmap_cs_configuration`,
  `pmap_has_iofilter_protected_write`; the archive's other 4 are not in the
  appendix); 68 are no longer referenced by VIRTBOARD: 6 `rorgn_*`, 30
  DART/SART/UAT/NVMe names, 14 IOMMU pmap calls (`pmap_iommu_*`,
  `pmap_*_iommu_*`) and 18 PAC/JOP, SME and monitor helpers (`ml_*_jop_*`,
  `pmap_sign_user_ptr`, `machine_thread_*sme*`, `bootstrap_instructions`, ...). The 19 `IOUnifiedAddressTranslator` class symbols are
  not compiled on VIRTBOARD: they belong to the KPIs VIRTBOARD does not export
  (ADR-169), not to anything we wrote. With the plain arm64 link (ADR-167) none of
  the 133 iig methods or 3 `OSAction_IOUserClient_KernelCompletion` symbols is
  undefined any more. xnu's `check_all_exports` no longer checks the 65 moved KPIs
  on the Apple boards (ADR-169). `Kernel/make.sh arm64` exits 0, `llvm-nm -u` prints
  nothing, and the image is `MH_EXECUTE ARM64 ALL` (see S07).
- GAP-15 Owner request Closed: `Kernel/libcc_kext` no longer exports any of the
  five strong names xnu defines, and no algorithm or mode changed. Using the
  library's kernel build defines (`KERNEL`/`__KERNEL__`, as in `src/cpu/probe.c`),
  the four mode and digest implementations take internal `cckeckext_` names
  (`cckeckext_sha1_di`, `cckeckext_des_key_set_odd_parity`,
  `cckeckext_aes_cbc_encrypt_mode`, `cckeckext_aes_cbc_decrypt_mode`); the
  public `ccsha1_di`, `ccdes_key_set_odd_parity`, `ccaes_cbc_encrypt_mode` and
  `ccaes_cbc_decrypt_mode` are kept only in non-kernel builds by
  `#if !defined(KERNEL) && !defined(__KERNEL__)` guards as thin wrappers.
  `g_crypto_funcs.c`, `cryptodispatch.c`, `cc_fips.c` and the digest callers
  use the internal names, so xnu's `bsd/nfs/gss/ccrypto.c` wrappers reach
  libcc_kext through the non-NULL table fields `cckeckext_crypto_functions()`
  fills. `cc_rand_generate` is neither declared nor defined in the kernel
  build (xnu's `int cc_rand_generate(void *, size_t)` owns the name); host and
  userland builds keep it and `stack_guard.c` still calls it.
  `Tools/ci/check-freestanding-link.sh` now compares the linked archive's
  defined globals against `Tools/ci/xnu-corecrypto-symbols.txt` (the five
  names, naming xnu's owners) and prints each offender and its object.
  `check-corecrypto-contract.sh` passes (0 of 103 units diverge),
  `check-freestanding-link.sh` passes (103 units, ld -r ok, 5 undefined
  symbols allowed), and the host suites pass (`libcc_kext_glue` 11,
  `libcc_kext_table` 59, `libcc_kext_table2` 136, `libcc_kext_registry` 68,
  `libcc_kext_des` 316, `libcc_kext_dispatch` 137, `libcc_kext_fips` 27;
  `libcc_kext_coverage` every floor held). On a fresh `.scratch/kernel/x86-lane0-3`,
  `Kernel/make.sh x86_64` compiled 1065 units, 0 failed, exited 0, and ld64 linked
  `kernel.unstripped` (`NOUNDEFS`, 0 undefined symbols, 23162512 bytes) with no
  duplicate-symbol errors.
- GAP-iig-kernel Closed: Tools/iig now emits the kernel half the DriverKit classes need
  to link: array-argument calls, `_Impl` defaults and public wrappers for owned classes,
  concrete non-owned `_Impl` declarations, `MetaClass::Dispatch` for owned non-root
  classes, weak LOCALONLY default definitions and the `CreateAction<M>` factory. The 38
  golden files are regenerated and `Tests/iig/driverkit-headers.sh` compiles all 18
  headers and their `.iig.cpp` in kernel mode (x86_64).
- GAP-kprng Closed for x86_64: PR #20 (`173983959b`) adds the owner's kernel PRNG
  `cckeckext_kprng_funcs` (`struct cckprng_funcs` of <corecrypto/cckprng.h>) in
  `Kernel/libcc_kext/src/rand/kprng.c`, which xnu registers from
  KLDBootstrap::loadKernelExternalComponents (patch corecrypto-linked-registration).
  The x86_64 link run at `173983959b` no longer reports it undefined; the duplicate
  symbols it stopped on next are closed under the GAP-15 owner request above.
- GAP-cc-kext-profile Closed: the 6 compiler-rt profile sources are built into
  libclang_rt.cc_kext.a; `Tests/toolchain/compiler-rt-kext/run.sh` passes 69 checks.
- GAP-libcc-arm64e Closed by ADR-167 (Wave 2 lane A); the owner agreed to the libcc_kext
  manifest change (2026-12-25):
  the arm64 kernel is plain arm64, and `Manifests/libcc_kext/manifest.toml` builds the
  arm64 archive `-mbranch-protection=bti` instead of `-arch arm64e` (`Kernel/libcc_kext`
  is unchanged). Before, the VIRTBOARD link printed
  `ld: warning: ignoring file .../libcc_kext/libcc_kext.a, building for macOS-arm64 but
  attempting to link with file built for macOS-arm64e` and left 16 corecrypto symbols
  (`_cc_clear`, `_cchmac*`, `_ccdrbg_*`, `_ccsha256_di`, `_cckeckext_*`, ...)
  undefined. If the owner keeps arm64e, the arm64 kernel cannot link it.
- GAP-trustcache: no trust cache load/query provider (AMFI interface); xnu's
  trust_cache_runtime_init() panics at boot without Image4 and AMFI interfaces. The
  runtime setup and the per-type load policy are ours (patch trustcache-runtime).
- GAP-16 `libfirehose_kernel` is not built; its source is libdispatch's firehose buffer
  (Apache-2.0), seeded in `old:Libraries/libfirehose_kernel`. `libcc_kext` now
  exists as `Kernel/libcc_kext` (BSD-2-Clause, ADR-12 amended): digests and HMAC are
  written — SHA-1/256/384/512 as `ccsha*_di()`, the `ccdigest_*` engine, `cchmac_*` and
  `cc_clear`/`cc_cmp_safe` — pinned to FIPS 180-4's and RFC 4231's examples by
  `Tests/host/libcc_kext`; the remaining families (AES modes, GCM, 3DES-CBC,
  ChaCha20-Poly1305, CTS, DRBG, RSA verify, `g_crypto_funcs`) are still to write.
  Apple's corecrypto and the MPL-2.0 NeoDarwinOS/corecrypto fork are reference only:
  no file from either is copied, and the API is implemented from XNU's own call sites
  (`libkern/libkern/crypto/register_crypto.h:201` lists every entry point).
- GAP-17 Closed. The GRUB-based rig in `Kernel/build/boot/` was removed with
  `Kernel/build/` in WP0.0.

**S06 x86_64 platform**
- GAP-18 No platform expert, CPU, interrupt-controller or ACPI kexts are built. Step P3
  of `Docs/design/w2d/design-platform-kexts.md` is done: xnu's `installhdrs` pass runs
  through `Kernel/make.sh x86_64 <run> installhdrs` (the framework lands in
  `<run>/x86_64-graphyx/xnu/dst/System/Library/Frameworks/Kernel.framework/Versions/A`
  with `Headers` and `PrivateHeaders`), `Kernel/kext.sh` compiles a kext against that
  framework with `-mkernel -fapple-kext` plus xnu's own kmod C++ start objects and links
  it with the stage-1 Apple ld64 `-kext`, and `Tests/kexts/probe/` proves it end to end
  (`kext-probe: 6 passed, 0 failed`): the bundle is `MH_KEXT_BUNDLE`, and the only
  undefined symbols are `_kprintf` and the kmod entry points. `ACPIPlatformExpert`,
  `ACPICPU`, the CPU interrupt controller and `ACPIRTC` (P4-P7) are written under
  `Kernel/Extensions/ACPIPlatform/` and built by `Kernel/kext.sh`;
  `Tests/host/acpi-tables/run.sh` passes 48 tests. A kernel collection packed by
  `Tools/kernelcache` from the x86_64 kernel, the pseudo kexts and
  `ACPIPlatform.kext` boots under QEMU: the loader maps the collection, xnu loads
  the kexts, and `ACPIPlatform` logs `RSDP 0x... rev 2, MADT cpus=1 ioapics=1,
  FADT boot_arch=0x... century=...` and `1 processors`.
  `Tests/boot/smoke-acpiplatform.sh` checks this in the boot CI job, and
  `Tools/ci/gates.sh` builds the kext and packs `boot.kc`. Two xnu patchseries were
  added: `kext-vtable-exports` (platform kext symbols in `Private.exports`) and
  `kext-version-five-digit-major` (accept the 5-digit major of `12377.121.6` in
  `OSKextVersion.c`/`OSKextLibPrivate.h`). Table mapping uses a mapper-less
  `IOMemoryDescriptor` (`kIOMemoryMapperNone`) because `super::start()` has not set
  the system mapper yet. GAP-39 is closed (ADR-127): the boot collection also
  carries `Image4.kext` (Image4/AMFI interfaces and TCHE trust-cache
  validation) and `Pthread.kext` (ADR-128), and patchseries
  `mockfs-memdev-base-64` fixes the mockfs pager base (ADR-130). With `rd=md0`
  mockfs mounts the T0 RAMDisk as root, xnu loads `/sbin/launchd` and T0 exits
  42 (`initproc failed to start ... exit status 42`); `Tests/boot/smoke-xnu.sh`
  checks the chain in CI (the loader publishes the RAMDisk range rounded up to
  whole pages, since `mdevadd` counts pages and mockfs otherwise truncates T0 to
  4096 bytes; ADR-130). The static trust-cache handoff now runs on x86_64
  (ADR-165, `Docs/design/w2d/static-trustcache.md`): the `-1` was
  `IODeviceTreeAlloc` releasing the flattened tree during `PE_init_iokit`
  (`SecureDTIsLockedDown()` is false on x86_64), before
  `load_static_trust_cache()`, and that free misread the loader's `{u32, u32}`
  `DeviceTree` entry as two `vm_offset_t` and freed live kernel memory (random
  `IODeviceTreeAlloc` panics). The loader no longer publishes `DeviceTree`, so
  xnu keeps the tree; it publishes `/chosen/memory-map` `TrustCache`
  `{u64 paddr, u64 length}` over `{num_caches = 1, offsets[0] = 8}` and a signed
  TCHE image, the stock lookup finds it (no xnu change), Image4 loads it as
  module 0 and finds
  T0's cdhash in it at exec; `Tests/boot/smoke-xnu.sh` and
  `Tests/boot/smoke-xnu-trustcache.sh` (a tampered cache, a T0 outside it and an
  unsigned T0 are refused) check this in CI. Open: CPU start, IORTC time and arm64 are not
  verified; arm64 publishes no `TrustCache` yet (it must lie below `segLOWEST`,
  after the device tree, `osfmk/arm64/arm_vm_init.c:1313-1347`).
- GAP-47 `IOACPIFamily` has no AML interpreter, prints `STUB` from unimplemented paths,
  and `startCPU` is a stub (BUG-14). Plan: uACPI (MIT) under our own platform expert,
  per S06. More than one x86_64 processor does not need it: ADR-360 to ADR-379.
- GAP-53 No PCIe ECAM support; configuration space is reached only through port I/O.

**S07 arm64 platform** — GAP-19 (Wave 2 lane A, partly closed): the VIRTBOARD board exists
as the `arm64-virtboard` patch series plus `Manifests/xnu/KernelSupport/VIRTBOARD`
(ADR-166..169); `Kernel/make.sh arm64` links a DEVELOPMENT `MH_EXECUTE ARM64 ALL`
kernel with nothing undefined, required by `Tools/ci/gates.sh`; every global
function starts with a BTI landing pad (`Tools/ci/check-bti.sh`, in the gates).
The owner accepted lane A's ADR-166 to ADR-173 (2026-12-25).
The loader builds the VIRTBOARD Apple device tree from AAVMF's FDT (ADR-170,
ADR-171; `Tests/boot/fdt-adt.sh`), and `Boot/run-xnu-arm64.sh` boots the plain
kernel on `qemu-system-aarch64 -M virt` with AAVMF to the "Darwin Kernel
Version 12377.121.6" banner, through VM, zone, kalloc_type (patchseries
`kalloc-type-empty-iterators`) and IOKit start (IONVRAM), then panics
"image4 interface not available @kern_trustcache.c:584": Image4 has to
ride in an arm64 kernel collection. `kernelcache --arch arm64` now builds the
arm64 collection layout (ADR-172, E5: header at the link address, members
regrouped through their split-seg v2 info, the `arm_vm_init` rules checked).
`Kernel/Extensions/VirtBoardPlatform` (platform expert, `GICv3`, `VirtBoardPMGR`
over PSCI, `PL031RTC`; design-arm64-board.md 2.9) builds for arm64 with
`Kernel/kext.sh`, as do Image4 and Pthread, all BTI-clean, and the
four-member collection boots: "Image4: Image4 and AMFI trust cache
interfaces registered", "VirtBoardPlatform: VIRTBOARD board, 1 CPU node(s), 4
/arm-io device(s), PSCI hvc", "VirtBoardPMGR: PSCI over hvc", "GICv3: child of
the platform interrupt controller" (the self-IPI arrives, `cpu_boot_thread`
completes). With the ramdisk read on arm64 too, two kernel stops fixed
(patchseries `storage-class-asserts`: "IOService.cpp:5457 Assertion failed:
ioblockstoragedriverClass"; `mockfs-memdev-4k-pages`: mockfs shifted memdev's
4 KiB page number by PAGE_SHIFT 14, "failed to create fictitious pages ...
rvalue = 5") and the RAM disk in whole 16 KiB pages (`arena_layout_aligned`),
it boots to T0: "BSD root: md0, major 1, minor 0", "argv[0]=/sbin/launchd",
"t0: exit 42", "initproc failed to start -- no exit reason available --
(signal 0, exit status 42 )". `Tests/boot/smoke-xnu-arm64.sh` checks that in
the CI boot job; the gates job builds the arm64 kexts and `boot.kc`. Since
ADR-165's exec policy the boot needs a trust cache ("Image4: exec of
launchd refused: no accepted code signature" without one): the loader
publishes `/chosen/memory-map TrustCache` on VIRTBOARD, the gates sign T0 with
16 KiB pages and build its TCHE cache with a per-build key (ADR-173), and the
smoke shows "Image4: cdhash ... is in the static trust cache: platform
binary" before exit 42 and boots a tampered cache to "panic ... failed to
load static trust cache module: 0". The cache lies above the kernel, which
only a DEVELOPMENT kernel accepts (`arm_vm_init.c`; ADR-173).
On both architectures the collection also carries `apfs.kext` (ADR-186), and
`Tests/boot/smoke-apfs.sh` boots it from an APFS root that `Boot/mkapfs` wrote,
plain and compressed (patchseries `mockfs-only-macho`: mockfs took any root
device, so an APFS one was served as `/sbin/launchd`). It mounts volumes for writing too
(ADR-223): `Tests/boot/smoke-apfs-write.sh` finds files again after a restart and a power
cut, on an NVMe disk with a volume of our `newfs_apfs`.
Dynamically linked programs run on both (ADR-187): `Tests/boot/smoke-userland.sh`
boots the root that `forge image userland` builds, with dyld, libSystem and the
libraries of `/usr/lib/system` at their macOS paths, each signed and in the trust
cache. Its init runs hello, hello-cli and the checks of memory, threads, queues,
loaded images and processes (fork, exec, spawn, signals), then mounts tmpfs (ADR-200)
with `mount_tmpfs` and checks files, names, renames, links, attributes, maps, holes and
limits on it, with vnodes taken away and with more in files than the page cache keeps
(240 checks). The root itself is read-only. This image has no launchd (process 1 is
`Services/launchd`, which has its own image, `Tests/images/launchd`, and its spec,
`Docs/spec/launchd.md`), no shell or shared cache yet, and no crash reporter reads the report of a program that dies.
It runs on several processors since ADR-570. Open: after the init panic xnu
panics again in `SavePanicInfo` ("Kernel data abort") and then
"pe_init.c:722 Assertion failed: panic_info", up to "Nested panic count
exceeds limit 5": the loader gives no panic region, so gPanicBase stays unset
("debug_log_init: Error!! gPanicBase is still not initialized"); routing
panic restarts to PSCI does not change it, since the nested panics come
first. Known limitations, unchanged: `GICv3` assumes the GICv3
redistributor stride of 128 KiB per CPU and the board pins
`gic-version=3`; `Tools/ci/check-bti.sh` checks global functions only
(local functions and code reached by indirect branch outside them are not
covered).
`Kernel/port/arm64/` to be deleted (BUG-07, BUG-16).

**S08 riscv64** — GAP-20: no build of `Kernel/port/riscv64/`; no LLVM triple patch
(BUG-15).

**S09 kernelcache** — ADR-84 to ADR-89 adopt the prelinked `MH_FILESET` collection
built by the `Tools/kernelcache` crate per `Docs/design/w2d/design-kernel-collection.md`.
Step 1 of its plan is done: the writer moved out of `forge` (`forge kernelcache` is removed;
`forge symbolicate` and the boot-collection S09 stubs are the only E-NOT-BUILT answers
left), and the crate builds the same collection as `kernelcache -o <out> <kernel>
[kext...]`, refusing an
ELF, a nested collection, a member that is neither `MH_EXECUTE` nor `MH_BUNDLE`, and
members that disagree on the cputype. `Tests/boot/smoke-kernelcache.sh` boots one on
x86_64 and `Tests/boot/smoke-arm64.sh` on arm64; a real XNU kernel is not covered yet.
Plan steps 3, 4, 7 and 8 are now implemented in the crate: `kernelcache -o <out>
--kernel <mach-o> [--pseudo <dir>] [--arch x86_64] [--map <path>] <kext-bundle...>` reads
kext symbol sets (`__LINKINFO`, XML), resolves `OSBundleLibraries` versions, applies
x86_64 local rebases, external binds and BRANCH relocations, patches `kmod_info`, and
writes the `__PrelinkInfoDictionary`/`_PrelinkKCID` plist; `kernelcache --check-only
<collection>` enforces the structural and prelink-plist contract (C1-C9 and section 7).
`cargo test --locked --manifest-path Tools/kernelcache/Cargo.toml` passes 22 tests
(zero-kext determinism, one-kext relocation/bind/prelink, build errors, planted-defect
rejection, CLI build/check round trip, plist/Mach-O/sha256 readers, vtable rules 1-6)
and `cargo clippy --locked ... --all-targets -- -D warnings` is clean. The loader opens
`\system\kernelcache` before `\system\kernel` (`Boot/loader/main.c`), and
`Boot/image.sh --kernelcache <file>` places a collection at `SYSTEM/KERNELCACHE` on
the ESP; `Tests/boot/smoke-kernelcache.sh` and `Tests/boot/smoke-arm64.sh` build their
collections with `--kernelcache` and check `LOADER kernel \system\kernelcache`. Both
smokes pass here (x86_64 collection `LOADER image=0x0000000140000000
handoff32=0x000000007d23c000`; arm64 collection boot and GOP mode). On x86_64 the
test kernel also starts the collection's kext member through its `_PrelinkKmodInfo`
`start` and logs `TESTKERNEL kc kext-start-ok` (L1); `mkkernel --kext` turns the
ld64.lld dyld rebase on the kext's `kmod_info.start` pointer into an LC_DYSYMTAB
local relocation entry the builder applies. Open: arm64 collection layout is refused
with an E5 message and the arm64 test kernel does not start the kext member yet; the
vtable rules (plan step 10) are unit-tested in `src/vtable.rs` but not wired into the
build (needs C++ kext metadata); fixture tests with Apple ld64 `-kext` kexts (plan
step 6) are not done; the real xnu build now links and exits 0 (GAP-15 closed), and a
real-kernel x86_64 collection carrying `ACPIPlatform.kext` packs and boots (S06). The
arm64 real-kernel collection (plan step 11 MILESTONE 2) is not done.

**S10 native drivers**
- GAP-22 No family or driver is built.
- GAP-43 Code that reported success it did not achieve: the IOUSBFamily reconstruction
  (transfers report the full length, device status always 0, pipe resets do nothing);
  `XHCIUSBBus.cpp:64-80` (`UIMClosePipe`, `UIMAbortPipe`, `UIMClearPipeStall` empty
  and successful); `XHCIMassStorageDisk.cpp:215-221` (`doSynchronize` sends no
  SYNCHRONIZE CACHE); `AHCIDisk.cpp:154,167-170` (hard-coded 512-byte sectors).
  The files were removed with WP0.0; the rule stays in force for the native S10 stack.
- GAP-48 XHCIPort and AHCIPort bypass `IODMACommand`, wait with `IOSleep`
  loops, run one command at a time and have no power management. Both are rewritten to
  the S10 driver construction rules.
- GAP-46 Closed. GPL-derived output is pruned, not shipped. `parser.c` and `lexxer.c`
  were removed from `Tools/mig/upstream/migcom.tproj/`; `VENDORS` lists both
  under `prune`, so `forge vendors check` fails if either reappears. The build
  parses with byacc and uses the hand-written scanner at
  `Tools/mig/scanner/lexxer.c`; no flex or bison output remains in mig.
  Closed for XNU the same way: the three Bison-generated files
  (`libkern/c++/OSUnserialize.cpp` and both
  `OSUnserializeXMLSharedImplementation.h` copies) are removed from the tree,
  listed under `VENDORS.prune`, and the pin is updated to the pruned tree
  (`c35cb043…`). The `xnu` build hook, `Tools/xnuhook`, plans their regeneration
  with byacc (`-p OSUnserialize`, `-p OSUnserializeXML`) and the post-steps of the
  grammars' header comments (licence header, `stdio.h` edit), reads the pruned list
  from the `VENDORS` entry forge pins the manifest's `source_root` with (both files
  are plan inputs, so a change re-runs the hook) and refuses to plan if a listed
  file is back in the patched copy; the W1 kernel build compiles that
  output. It cannot compile it before W1: both parsers include
  `DriverKit/OSObject.h` (iig, S10) and the mig headers of `osfmk/mach/*.defs`,
  and byacc's two-argument `realloc` clashed with the grammars' three-argument
  macro — closed by `Tools/toolchain/buildtools/byacc/patches/01-yaccpar-parenthesised-realloc.patch`,
  which parenthesises the skeleton's two calls as the grammars do; the patched byacc's
  output compiles and grows its stack 1200 deep, and the unpatched one is
  refused, in `Tests/toolchain/byacc-realloc/run.sh` (`Tools/xnuhook/README.md`
  lists each remaining blocker). An earlier
  `Kernel/build/gen-parsers.sh` ran `byacc -P` on both grammars with no prefix,
  which made `OSUnserialize.y` reentrant against its own `yylex()` and gave both
  parsers the same `yyparse`; it is gone. The `IOPCIFamily` pciutils patches
  and `iig_shims.h` named in older text are no longer in the tree.
- Names and versions that software looks up are macOS's (ADR-840): `Pthread`, `apfs` and
  `IONVMeFamily` have Apple's bundle identifiers, the kernel is Darwin `25.5.0`, libc++
  has the Mac's version number, and the SDK names the `macosx` platform. The xnu
  patch `kext-version-five-digit-major` is gone. Open, waiting for probes R280 and R281:
  the identifiers of `Image4` (and with it the patch `kec-project-prefix`), `tmpfs`,
  `ACPIPlatform` and `IO82574L` (`Tools/ci/mac-kext-ids.txt`), Apple's kext version numbers,
  and the versions of the libraries no Mac has shown yet.
- GAP-52 Closed in the tree: the kexts that used `org.graphyx.*` bundle IDs where the
  macOS family's bundle ID is required for matching were removed with WP0.0. The rule
  stays for re-imports and rewrites: a kext uses its macOS family's bundle ID.

**S11 foreign drivers**
- GAP-23 Closed: superseded by ADR-14.
- GAP-24 FreeBSDPort was removed with WP0.0; the rewrite under S11 starts from history
  (`old:Kernel/Extensions/FreeBSDPort`), not from the tree, and must not repeat what the
  old copy did (2/10): 29 functions were unimplemented, `sysctl` handlers reported
  success without acting (BUG-19, BUG-21); it did not compile (BUG-11); it built against
  XNU private headers, so no stable interface was possible; it had no IOService class,
  `Info.plist` or build wiring; its own `mbuf` duplicated XNU's; its 95 files had no
  licence header and it had no `LICENSE`.

**S12 code signing and policy** — GAP-51: `CoreEntitlements` is a forwarder with no
implementation. GAP-25: nothing parses or applies signatures; no
`codesign` tool. GAP-39 is closed by ADR-127: `Kernel/Extensions/Image4`
(`org.graphyx.kec.Image4`, packed in the boot kernel collection) registers our own
`img4_interface_t` (`i4if_version = 1`) and AMFI trust-cache interface before
`trust_cache_runtime_init` (`osfmk/kern/startup.c:867`), as a Kernel External
Component loaded by `InitIOKit` (patchseries `kec-project-prefix` accepts the
`org.graphyx.kec.` prefix with `AppleKernelExternalComponent`). It validates every
trust cache as a TCHE image signed by the GRAPHYX production key and refuses
unsigned, unknown or malformed images (`Tests/host/image4`). ADR-165 adds the
build-time signer `Tools/tcsign` (`Tests/host/tcsign`): each build signs its static trust
cache with a key generated for it (key id 2), whose public half only that build's
Image4 accepts besides the production key; `forge codesign` hashes 4 KiB pages for
x86_64 and prints the cdhash (`--cdhash`); the loader publishes the cache on x86_64 and
Image4's MAC policy (`mpo_vnode_check_signature`) makes a cdhash in a static cache a
platform binary; its exec check (`mpo_cred_label_update_execve`) refuses an executable
that is unsigned or whose cdhash is in no trust cache. ADR-790 to ADR-799
(`Docs/design/CODESIGN-ENFORCEMENT.md`): every accepted signature runs with
`CS_ENFORCEMENT`, `CS_KILL` and `CS_HARD`, so xnu checks each page at its fault; a trust
cache entry says whether its code is part of the system; the policy validates libraries
and mapped code (`mpo_file_check_mmap`, `F_CHECK_LV`), answers entitlements only for a
valid process, decides what dyld allows (`Libraries/libamfi` asks it) and who may debug
whom (`Tests/boot/smoke-codesign.sh`). Left for later waves: IMG4/IM4P parsing, trust
caches loaded after boot, team identifiers and certificate chains, and the
production-key signing step (the seed is the owner's and is not in CI).

**S13–S18 runtime and services** — GAP-50: `Kernel/IOKitUser/stubs/` held stub
functions, which the design forbids; `Kernel/IOKitUser/` was removed with WP0.0 and
the stubs must not come back. GAP-26: none built. Seeds are read from history
(`old:` paths): Libsystem (macOS 12 era), dyld-1066.8 with its cache builder, objc4,
CF (about 10.11 era), launchd-842, NextBSD libxpc (BSD-2), an os_log reimplementation
(BSD-2), configd, mDNSResponder,
notifyd. All need updating to current tags.

**S19 filesystems** — GAP-27: hfs and msdosfs vendored, unbuilt. APFS is no longer
the planned Rust `apfs-core` crate: ADR-117 made it a from-scratch, clean-room C
implementation from Apple's public reference, in `Kernel/libapfs/` (phase 0
read-only core merged; host suites `Tests/host/apfs_core/`, `apfs_read` and
`mkapfs`; `Kernel/Extensions/apfs` mounts it read-only as the root, ADR-186; not
yet: sealed volumes, several volumes in a container; design set in
`Docs/design/apfs/`; writing since ADR-223, except to volumes with clones or snapshots; later phases in its `roadmap.md`). GAP-72 Open:
`Tests/host/apfs_codec`, which checks the decmpfs decoders against the system zlib
and libcompression, runs in full only on a Mac by hand. The gates image has no zlib
headers and Linux has no libcompression, so CI reports it as skipped (exit 77), and
the macOS lane of `corecrypto.yml` does not run it. Follow-up: run it in that lane,
and add `zlib1g-dev` to `Tools/ci/Containerfile` so the zlib cases run on Linux.
GAP-44: hfs was edited in place (BUG-28) and neither hfs
nor msdosfs records its Apple release tag.

**S22–S25 graphics and AppKit** — GAP-28: only the window server's core runs. It is designed
(`Docs/design/WINDOWSERVER.md`, ADR-400; behavior in `Docs/spec/windowserver.md`); step 1 of
`Docs/design/WINDOWSERVER-WORK.md` (WS-1 to WS-8: regions, wire format, scene, compositor,
router, pacer, shadows, HID), step 2 (the server and the client half) and step 3 (both joined,
with restarts) are built, each with a host suite under `Tests/host/skylight_*` that the clang
Linux jobs of `corecrypto.yml` run (ADR-590 to ADR-596). Of step 4 the Mach transport runs in
GRAPHYX (WS-20, `Tests/boot/smoke-windowserver.sh`, ADR-650 to ADR-655), and windows are seen on
QEMU's screen, also after the server was killed (WS-22, `Tests/boot/smoke-windowserver-display.sh`,
ADR-656, ADR-657). The service is a job of launchd, which brings the windows back after a kill
(WS-24, `Services/WindowServer`, ADR-658; the same script's `service` plan).
IOSurface has its kernel part and framework (WS-21, `Tests/boot/smoke-iosurface.sh`, ADR-660), and
the server draws from surfaces too. Keyboards and mice of IOHIDFamily reach the key window (WS-23,
`Tests/boot/smoke-windowserver-input.sh`, ADR-663 to ADR-665), tablets too, with the default repeat;
the user's settings for repeat and speed are not read yet, and the pointer has no acceleration.
The displays are Apple's IOGraphicsFamily with two drivers of ours, for the firmware's framebuffer
and for virtio-gpu (ADR-610 to ADR-616, `Tests/boot/smoke-display.sh`). Not yet: more than one
display of a device, a virtio-gpu behind an IOMMU (ADR-614; it waits for a kernel of ours that
turns one on), and a driver for the graphics chip of a real PC.

**Known gap: a machine that stood still** — the limits of `IONVMeFamily` (30 seconds for a request)
and `IO82574L` (1 second for a transmit) are taken from the clock, which goes on while a virtual
machine stands still. After a longer stop the driver may reset a device that had no time to
answer. The NVMe driver then sends its requests again and fails one only at the fourth try; the
network driver drops the packets that were on their way, which the protocols above it send again.
`VirtIOGPU` counts only the time in which it could look (ADR-614).
AppKit is designed
(`Docs/spec/AppKit.md`, ADR-990 to ADR-1004, probe requests R370 to R373) and has no code yet.
QuartzCore (Core Animation) has its model: layers, transactions and animation values in C, proved
by five host suites and compared with a Mac (R350 to R357), and the classes over it, which run in
GRAPHYX (`quartzcore` in `Tests/boot/smoke-userland.sh`). It draws nothing: the commit, the render
tree and pixels are its next phases (`Docs/spec/QuartzCore.md`, ADR-960 to ADR-967).
CoreGraphics has phases 1 to 3 of 12 (`Docs/spec/CoreGraphics.md`, `Docs/design/COREGRAPHICS.md`,
ADR-890 to ADR-908): the public headers of phases 1 to 9, geometry, colours, paths, data providers,
images in memory, bitmap contexts with fills, strokes, clips and the state stack, gradients,
shadings and patterns, 309 exported names of 863. Host suites: `Tests/host/coregraphics_*`, with a
stand-in for the Core Foundation runtime (`Tests/host/corefoundation`). `coregraphics_measured`
compares the lines that macOS printed for 14 probes, arm64 and x86_64 each with its own: what is not
the same is listed, with a bound each, or waits for a later phase. Patterns (R320) are not measured
yet, and R314 to R317 ask what the other probes left open. Speeds (`Tests/host/coregraphics_bench`,
1024 by 1024 BGRA, Xeon at 2.30 GHz, a shared virtual machine): an opaque full rectangle 0.13 ms, a
half transparent one 0.21 ms, 2000 circles of radius 4 in 4.4 ms, 2000 lines of width 1 in 3.6 ms
and of width 5 in 25 ms, a linear gradient 2.1 ms, a radial one 2.6 ms, a pattern 0.9 ms and a
turned one 55 ms. macOS's times are of an M3 Pro (R318), another processor, so the two are not
compared.
Known limit: 1000 nearly level lines in one shape over a million pixels take 5.3 s. Every pixel is
passed by more than 32 lines and is sampled, and no row has the 2048 edges that make it crowded, so
each line is looked at again in each pixel that it passes. Sampling a whole row at a time, with each
line followed along the row once for each of the 16 heights, would end that; it is not
written.
CoreText is designed
(`Docs/spec/CoreText.md`, ADR-930 to ADR-946), and the first of its phases is coded: the font file
parser, `PrivateFrameworks/FontServices`, reads TrueType, CFF and variable fonts into metrics,
names and outlines (`Tests/host/fontparser`, and `/bin/fontservices` of the userland image). Its
outlines, boxes and advances of the test font equal those of macOS 26.3, whose answers to the ten
probes R330 to R339 are recorded. Shaping, layout, the font registry and the fonts we ship are not
coded. What `Frameworks/CoreText` builds today is a 5x7 bitmap face, which phase 1b
removes. The old-tree seeds
(read from history) — AppKit, Foundation, CoreGraphics and QuartzCore — are
Cocotron-lineage (MIT), API about the 10.6 era; the old WindowServer targets FreeBSD
devices and is not reusable (ADR-161 rules all of them out as seeds); the old `CoreGraphics/Makefile` linked with
`-undefined dynamic_lookup`.

**S20, S21, S26–S36** — GAP-29: not started. (GAP-29 is used for every subsystem that has
no code at all.)

**Spec room (L13, section 2.3)**
- WP0.10 Closed: the probes ran on Apple hardware and the specs cite the runs. The
  owner ran the queue on an M3 Pro (Mac15,6, macOS 26.3 build 25D125, kernel
  `RELEASE_ARM64_T6030`), natively as arm64 and as x86_64 under Rosetta, and
  `syscall/files` again on an HFS+ image. The two results files are committed unedited
  as `Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt` and
  `Tests/probes/results/20261130T085437Z-Mac15,6-25D125-workdir.txt`; every probe
  section in them ends `== exit 0`. The seven specs in `Docs/spec/syscall/` cite them
  as O-sources, and every run-time claim is settled for arm64 by a `translated=0` line,
  with `syscall/files` settled on APFS and on HFS+. No arm64 line contradicts a spec
  claim. Still `pending-probe`, waiting for a `translated=0` run on an Intel Mac: the
  x86_64 claims of `trap.md` (claims 1 and 2, and the x86_64 halves of 4 to 7) and
  the x86_64 page size in `mmap.md` (claim 3). The Rosetta sections are recorded but
  settle nothing; one differs from the spec: under Rosetta `syscall/trap` prints
  `absent carry=1 value=33558432 second=0`, `rax` keeping the number passed
  (`0x2000fa0`) instead of `ENOSYS` (78). Not probed and still open in the specs:
  `reboot(RB_HALT)` as the super-user, and `open-close` on HFS+.
  Before the run: `Tests/probes/run.sh` builds each probe with `xcrun clang`, runs it as
  an ordinary user and writes one results file with the machine's facts;
  `Tests/probes/REQUESTS.md` holds the request format, the owner's run instructions,
  the merge procedure and requests R1-R7. The probes compile only against the macOS SDK
  and nothing in CI runs them; CI checks the runner with `bash -n`, shellcheck and the
  host-tool gate, and runs it against stand-ins for the macOS commands
  (`test_probe_runner` in `Tests/tools/run.sh`); the probes pass the format gate.
  2026-12-29, requests R10 to R13: the four Foundation probes ran on the same M3 Pro,
  macOS 26.3 (25D125), not the 26.5 target, and every section ends `== exit 0`. The
  results are `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt` and, for
  `foundation/classes` with run-time tagged samples,
  `Tests/probes/results/20261229T085920Z-Mac15,6-25D125-disk.txt`. They fill the
  library of all 274 Objective-C classes in `Docs/spec/Foundation.md` (Foundation 213,
  CoreFoundation 31, CFNetwork 29, libobjc 1); F1 may start on them after the F0
  review (ADR-290, ADR-302), and the networking classes are planned as
  `CFNetwork.framework` (ADR-313). Still open: the run on 26.5; every x86_64 claim,
  since those sections ran under Rosetta; the library that defines each protocol; the
  limits of tagging; which classes decode without an allow-list entry; and CFNetwork's
  versions, exports, bridged types and linking. R8 and R9 are still open too.
  Stage A5 adds R14 to R16, R60 to R69, R74 to R77 and R80 to R83, observed on
  macOS 26.3 (25D125), not the 26.5 target, in
  `Tests/probes/results/20261230T173430Z-Mac15,6-25D125-disk.txt` and
  `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`.
  2026-12-31, request R50: `commoncrypto/publickey` ran on macOS 26.3 (25D125), in
  `Tests/probes/results/20261231T112923Z-Mac15,6-25D125-disk.txt`, and libcommonCrypto now
  answers as it did (ADR-357). R51 asks for the rest; 26.5 and native x86_64 are open.

**Repository-wide**
- GAP-60 Closed. The tree is now the section 3.2 layout (ADR-30): the imported desktop
  tree, `Kernel/build/`, `Kernel/port/{arm64,riscv64}/`, `Kernel/kext_tools/`,
  `Kernel/IOKitUser/`, the unbuilt kexts in `Kernel/Extensions/`, the Makefile-era
  files in `Tools/` and `Tests/`, and test programs under `Apps/` are removed; the
  old tree is read only from history (`old:` paths, `git show 5112c72bc:<path>`).
  The hello programs moved to `Tests/apps/` and build there. This closes or moves
  GAP-17, GAP-30 (old-tree part), GAP-37, GAP-49 and the old-tree parts of GAP-42
  to GAP-48; those items apply to whatever is re-imported.
- GAP-34 x86_64: XNU panics on non-Intel processors and needs Intel timing data; QEMU
  smokes need an Intel CPU model, and AMD support needs the ADR-20 patch.
- GAP-35 XNU's own host tools (`SETUP/config`, `doconf`) need bison, flex and csh;
  ADR-21 replacements do not exist.
- GAP-36 Closed (see "Gap closure after P4"; the `targets` part in the S01 done-when 3
  note above). Original report: `forge` rejects dependencies within one layer and knows only seven layers —
  `build-toolchain` and `test` are missing (`Tools/forge/src/graph.rs:5-13`); it checks
  `targets` on every manifest rather than the selected ones (`main.rs:139-148`);
  manifest discovery no longer skips the removed old tree; the manifest has no keys for
  output kind, versions, re-exports, install path, external source roots, build hooks or
  upward links (SYSTEM-DESIGN S01).
- GAP-37 Closed. `Kernel/build/mig/bin/migcom` was removed with `Kernel/build/` in
  WP0.0. Provenance for migcom is in `VENDORS` (GAP-58), and `Tools/mig/_PROVENANCE`
  stays beside it: `Tools/mig/build.sh` reads its `Tag:` line for `MIG_VERSION`. The
  patches live in `Tools/mig/patches`.
- GAP-40 **closed**. GitHub's runner image ships bison, flex and m4, so CI needs its own
  container (SYSTEM-DESIGN 2.2, 5.6). `Tools/ci/Containerfile` is that container: base
  `ubuntu:24.04` pinned by digest; apt reads only the 2026-11-27 archive snapshot,
  pinned above anything installed, and the image build fails if any installed package
  differs from the snapshot (ca-certificates and openssl are bootstrapped from the live
  archive and then brought back to their snapshot versions); Rust 1.97.0 from a
  checksum-pinned rustup with auto-install off, so a `rust-toolchain.toml` that names
  another version fails the gate. It has two targets. `gates` has no compiler or linker
  of its own and no GNU binutils: its build fails if bison, flex, m4, ld, as, ar or
  another binutils program is present (`command -v ld ld.bfd as` prints nothing and
  exits 1). `stage0` adds clang, lld and LLVM 18 and cmake, which bring binutils as a
  dependency of clang-18; it only builds the stage-1 LLVM component, which links with
  lld and archives with llvm-ar. The `ci` workflow computes the LLVM key in stage0,
  restores the entry and runs `gates.sh` and the four boot smokes in `gates` with the
  stage-1 `bin` first on PATH, so forge, the build tools, the loader and the test kernels
  are built by the stage-1 clang 21.1.6 and lld
  (CI run 46286812390: the gates job prints
  `InstalledDir: /src/build/toolchain/384bd5bd…/bin`, all gates and the smokes pass;
  under the current key, CI run 46330253714
  prints `InstalledDir: /src/build/toolchain/76b9aace…/bin` and passes both jobs);
  `stage1-buildtools.yml` builds and verifies the build tools the same way
  (CI run 46297549077). No CI job installs
  from the runner's apt. ADR-35 records why `stage0` keeps binutils and the one place
  GNU ld still runs there: 7 times in the LLVM configure, for two cmake
  compiler-identification links and five `--help` probes, whose output is discarded. The
  LLVM build itself passes `-fuse-ld=lld` to every link since key `76b9aace…`
  (CI run 46303103684).
- GAP-45 Closed in the tree. The files with no licence header beyond GAP-42, the
  keyboard files of `ApplePS2Controller` (PureDarwin) and all 95 files of FreeBSDPort,
  left with WP0.0: `git ls-files Kernel/Extensions | wc -l` prints `0` at `ad335f6fc7`.
  The rule stays for whatever is re-imported: a file without a stated licence is not
  used and is rewritten (ADR-27).
- GAP-49 Closed. The old kext build under `Kernel/Extensions` (Makefiles and
  scripts) was dead and built nothing; removed with WP0.0.
- GAP-57 Closed. Every tracked file outside the `VENDORS` trees names its licence in its
  first two lines, except the fifteen files `Tools/ci/spdx-exempt.txt` lists by name (the
  two licence texts, the Contributor Covenant, the two `Cargo.lock` files,
  `Tools/forge/deployment-version` and mig's nine golden stubs (ADR-39)), each with its
  reason in ADR-37. An exemption
  waives the header only: a header the file has is judged by the licence policy, and
  without one its first 40 lines must not be a prohibited licence text. The 65 files
  that had none got one, the migcom and xnu patches with the licence of the file they
  patch. `Tools/ci/check-spdx.sh` and `forge audit license` take `git ls-files` (and fail
  when it fails), read the same exemption list and the same first 8192 bytes, refusing a
  NUL there, and apply one rule (`license::judge_owned`). `Tests/gates/planted.sh`
  plants a `.md`, a `.S` and a `.ld` without a header, a GPL SVG header, a stale
  exemption, an exempt file with a GPL header and with GPL text (LGPL-2.0 and CC BY-SA
  4.0 texts included, every family named), a NUL in the window, a header past 8192 bytes
  and a failing `git ls-files`. The gate at `028c8a4b25` accepts the first five
  (`planted gate tests: 44 passed, 5 failed`); the gate at `4a58dcbdae` accepts the next
  four and fails the last without naming git (`49 passed, 6 failed`). Evidence:
  `Tools/ci/gates.sh build/toolchain/76b9aace… origin/darwin-clean..HEAD` in the gates
  image at `e19188c53a` exits 0 with `SPDX gate: OK`, `planted gate tests: 60 passed, 0
  failed` and `all gates passed`; CI cannot show it on the branch, because a `wp/`
  branch cannot read the LLVM cache (GAP-64); `darwin-clean`'s CI at the merge
  `ad335f6fc7` prints `SPDX gate: OK` and `planted gate tests: 60 passed, 0 failed`
  (CI run 46330253714, gates job). Still to
  do: adopting `CC-BY-4.0` for `Docs/CODE_OF_CONDUCT.md` is the owner's decision (its
  own ADR). `Tools/toolchain/llvm/_PROVENANCE` took its header, and left the list, with
  the LLVM input change of `wp/stage1-w0-close`. Originally: 173 files had no header
  (`AHCIPort`, `XHCIPort`, `Kernel/build`, `Tools/mig/include/mach`, the old
  `Tools/` scripts, every `manifest.toml`, the CI workflow); they left with WP0.0 or
  were fixed.
- GAP-58 Closed. Every `VENDORS` entry names its `_PROVENANCE` file with `provenance`:
  `Kernel/_PROVENANCE` (xnu), `Tools/mig/_PROVENANCE`,
  `Tools/toolchain/llvm/_PROVENANCE`, `Tools/toolchain/byacc/_PROVENANCE` and
  `Tools/toolchain/unifdef/_PROVENANCE`. `forge vendors check` fails unless each file has
  exactly one upstream URL, tag, commit and licence line, and one patch line where the
  entry has patches, each equal to the entry (the pin read whole, as `llvm/fetch.sh`
  reads it), and it and `check-vendored-licenses.sh` judge every entry's licence,
  fetched trees included (byacc's `LicenseRef-public-domain` failed and is now
  `LicenseRef-PublicDomain`). `forge vendors import` rewrites the record with the pin
  (ADR-37). Owner's statement: all changes are published, so APSL-1.0 and APSL-2.0 are
  acceptable, and the GNU family (GPL, LGPL, AGPL) is excluded from the codebase,
  fetched trees included; the Linux build host's own system libraries (glibc, the
  libgcc crt objects, libstdc++ and libgcc_s) are host environment, not codebase,
  and ship in nothing (ADR-40). So migcom's licence is `APSL-2.0 AND APSL-1.0` (its `mig.sh`
  is APSL-1.0, kept as is), and byacc's `config.guess` and `config.sub`
  (GPL-3.0-or-later) are under its `prune`: `Tools/toolchain/buildtools/fetch.sh`
  removes them after the fetch and refuses a copy that holds one again, and `forge vendors
  check` fails if either is in `build/vendor/byacc` (it passed such a copy at
  `a489a2eb68`). A planted tag in `Kernel/_PROVENANCE` passes `forge vendors check` at
  `028c8a4b25`; a noted tag plus a second tag line passes it at `4a58dcbdae`; both fail
  now, and the forge unit test `provenance_must_repeat_the_pin` plants each field.
  Evidence: the same gates run prints `vendors gate OK: 2 vendored trees match their
  pins; 5 _PROVENANCE files match VENDORS`, as does `darwin-clean`'s CI at `ad335f6fc7`
  (CI run 46330253714, gates job).
  Originally: `Kernel/_PROVENANCE` described kexts that were not in the tree, and
  `Kernel/build/mig` and `Tools/mig/tests/mach` were copied Apple trees with no
  provenance; all three went with WP0.0.
- GAP-59 Closed (see "Gap closure after P4", ADR-32). Original report: no merge carried
  a review score (section 2.7); most subjects exceeded 50 characters; scope prefixes
  mixed `Docs:` and `docs:`; stray files `Tools/mig-mvtmp/.gitignore` and
  `Apps/.tmp_bad_manifest`, both gone.
- GAP-42 Closed in the tree: `Kernel/Extensions/IOUSBFamily/src/IOUSBController.cpp`,
  `IOUSBControllerV2.cpp`, `IOUSBDevice.cpp`, `IOUSBInterface.cpp` and
  `include/IOKit/usb/IOUSBController.h`, PureDarwin's reconstruction of Apple's closed
  classes with no licence header, were removed with WP0.0. The rule stays for
  re-imports: they are not brought back; a native USB host stack designed in S10
  replaces them (ADR-27).
- GAP-41 XNU's system-call and libsyscall generators use host sed, awk and Perl
  (`bsd/kern/makesyscalls.sh`, `libsyscall/xcodescripts/*.pl`); no Rust replacements
  exist. The kernel side now runs at all: `syscalls::generate` feeds the unifdef'd
  `bsd/kern/syscalls.master` to the tree's own `makesyscalls.sh` and exports
  `sysproto.h` and `syscall.h`, so no kernel source stops on them any more. The
  host `sed`/`awk` dependence and the `libsyscall` Perl generators are open.
- GAP-38 The seeds under APSL-1.1/1.2 (`IOACPIFamily`, `AppleAPIC`, `AppleI386PCI`,
  much of `IOPCIFamily`, parts of `hfs`) were removed with WP0.0; a re-import under an
  APSL version other than 1.0 or 2.0, the two the owner accepted (GAP-58), needs ADR-22
  confirmed first. Still open: the CDDL DTrace files in `Kernel/xnu` need ADR-22
  confirmed.
- GAP-30 Closed. The old tree — with its GPL/LGPL/AGPL material: autotools
  `config.guess`/`config.sub` and m4 files, GCC dump files under
  `old:BSD/lib/ncurses/obj_s`, LGPL `dtrace_ctf`, NSS-derived tri-licensed files
  in Security, and the URW fonts — was removed with WP0.0. GAP-46, the last GPL
  item, is now closed: the migcom parser and scanner and XNU's two Bison outputs
  are pruned from the vendored trees, listed under `VENDORS.prune`, and
  regenerated with byacc by the build.
- GAP-31 Closed for xnu: `VENDORS` records the upstream, tag, commit and tree for it
  and for migcom, and `forge vendors check` verifies both against git in CI. Every tree's
  `_PROVENANCE` file is now held to its `VENDORS` entry as well (GAP-58, closed).
- GAP-32 Closed. Paths named in older documents that did not exist: `Docs/rfc/`,
  `.mlai/DECISIONS.md`, `Tools/license-audit.py`. The legacy `Docs/DESIGN.md` now
  points at `Docs/design/`, `Docs/design/DECISIONS.md`, `Tools/ci/check-spdx.sh` and
  `forge audit licenses`, and `Tests/tools/run.sh` fails if any of the three returns.
  `Tests/perf/` and `Tests/kpi/` are referenced only as planned W2 paths. `Tests/apps/`
  exists (WP0.0); top-level `Libraries/`, `CoreServices/`, `BSD/`, `SysApps/` were
  removed with the old tree.
- GAP-33 Closed. CI runs `cargo test`, clippy with `-D warnings`, `forge vendors check`,
  the x86_64 and arm64 builds, the Mach-O assertion, the negative fixtures, the mig
  build and smoke, the loader build and all four boot smokes (`.github/workflows/ci.yml`).
  riscv64 user space is not built (ADR-03).

## Exit criteria for W0 and W1

### W0 phase plan

The remaining W0 work runs in four phases on parallel worktrees, merged in order.
Every phase branch must pass the full gate suite (format, host-tool, cargo test,
clippy, vendors, negative fixtures) and score 8/10 before it merges.

- **P1 — forge core (worktree wt-B, branch `wp/forge`)**: GAP-01 — emit Mach-O for
  x86_64 and arm64 with the existing ELF path kept for riscv64; honour `kind`
  (dylib builds a dylib, not an `ar` archive); replace `process::exit`/`unwrap`
  in library code with error returns (BUG-27 remainder, GAP-02–06).
- **P2 — stage-1 toolchain (wt-A, `wp/toolchain`)**: run the stage-1 build to
  completion, make `--verify` rebuild from source and compare hashes instead of
  trusting its own output (GAP-55), and record the cache layout.
- **P3 — gates and provenance (wt-C, `wp/gates-ci`)**: host-tool gate covers
  `Tools/toolchain/` and every script (GAP-10); the §5.6 gate list runs in CI
  (GAP-40); SPDX sweep over the remaining files (GAP-45/57); `_PROVENANCE` for
  the remaining trees (GAP-58).
- **P4 — re-audit (lead)**: after P1–P3 merge, rescore every area in the summary
  table against the 8/10 bar and update STATUS.md.

P1–P3 are merged (`f9115e8b0a`, `b8a715c9ec`, `93a3f2213b` + `cddbe0a56c`, merged as
`f2cdb4d701` and `43757342b4`) and P4 updated the summary table above. What those
phases did not finish was finished by the W0 lanes A to F (summary): CI runs in the
`Tools/ci/Containerfile` image and builds with stage 1 (GAP-40, closed), and the
stage-1 reproducible rebuild, which P2 left unproven, was observed end to end under
cache key `af8a5c44…` (GAP-55 entry below) and since under `76b9aace…` (GAP-61).

### Gap closure after P4

The entries above record the tree at `b1746b5ce`. What changed since, with the check
that backs it:

- GAP-46 **closed**: XNU's `libkern/c++/OSUnserialize.cpp` and both
  `OSUnserializeXMLSharedImplementation.h` copies are removed and listed under
  `VENDORS.prune`; the pin is the pruned tree `c35cb043…`; `Tools/xnuhook` plans
  their byacc regeneration and its `cargo test` runs the plan with the stage-1 byacc
  (prefixes, which parser is reentrant, the post-steps' output, determinism,
  refused requests). Since W0 lane E, `forge build xnu -t x86_64-graphyx` and `-t
  arm64-graphyx` run the hook and the plan's edges and exit 3 with `E-NOT-BUILT S05`; the gate checks both, and
  for each `ninja -t query build.ninja` must list `VENDORS` and
  `Kernel/manifest.toml` as inputs of the generator edge. The hook reads the
  pruned list from the `VENDORS` entry forge pins the manifest's `source_root` with,
  instead of repeating it (`a_file_vendors_prunes_is_refused_in_src` failed on the
  code before); both CI jobs passed at `79ca0278cd`
  (CI run 46291807169).
- GAP-02 **closed**: compile rules carry `-MMD -MF $out.d` with `depfile`/`deps = gcc`;
  touching `Foundation/libhello/include/hello.h` recompiles and relinks.
- GAP-03 **closed**: `.c`, `.m`, `.mm`, `.cpp`/`.cc`/`.cxx` and `.S`/`.s` have rules,
  and each kind links where its layout puts it: `X.framework/Versions/<v>/X` with
  `Versions/Current` symlinks and an `@rpath` install name; `<b>.app`, `<b>.xpc`,
  `<b>.dext`, `<b>.plugin`, `<b>.bundle` and `<b>.kext` under `Contents/MacOS/`, with
  `Info.plist` copied in. A kext links with Apple `ld64 -kext` because `ld64.lld` has no
  kext mode. Eleven unit tests in `Tools/forge/src/ninja.rs`.
- GAP-04 **closed**: every Darwin compile carries `-isysroot sysroot`, the per-build
  sysroot `build/<target>/sysroot/`, and a dependent gets `-I` and `-L` for its
  declared deps' parts of it, `sysroot/<dep>/usr/include` and `sysroot/<dep>/usr/lib`,
  and links the library staged there (GAP-65, unit-tested). Linking a producer's `.tbd`
  stub stops at `E-NOT-BUILT S03` until something writes stubs.
  `forge build` succeeds for x86_64 and arm64. `riscv64-graphyx` is refused with
  `E-NOT-BUILT S08` (exit 3) until the ADR-03 riscv64 Mach-O target exists; before
  that it built ELF for an unknown OS, which ADR-03 rejects.
- GAP-06 **closed**: `forge graph --forbid` lists every fenced internal edge and exits 1
  after the list (`rejected_edges()` in `Tools/forge/src/graph.rs`, pinned by a unit test
  and a negative case). `forge test` runs every `Tests/**/test.toml` of kind `script`,
  `host` or `qemu` (a qemu test runs a boot script until S09 builds images; a file
  without `kind` is a schema fixture), and `forge image`
  builds `Tests/images/<name>` or `Images/<name>` (ADR-187).
  `symbolicate` (S34) reports E-NOT-BUILT and exits 3, which CI asserts. The boot
  collection moved to the `Tools/kernelcache` crate (ADR-84 step 1), so `forge kernelcache`
  is gone. `codesign` (S12) is built: `forge codesign [--verify] [--identifier <id>]`
  embeds an `LC_CODE_SIGNATURE` holding a SuperBlob whose SHA-256 `CodeDirectory`
  (v=0x20100, ad-hoc flag, 16 KiB pages) covers the finished file, growing
  `__LINKEDIT` to include it; `--verify` recomputes every page hash and fails with
  `E-CODESIGN` when one differs (`Tools/forge/src/codesign.rs`). `Tests/forge/codesign`
  signs a generated Mach-O, verifies it, flips one byte and requires the refusal;
  the gates sign one of the whole-tree build's own link outputs and require the
  tampered copy to fail.
- GAP-36 **closed**: nine layer fences and same-layer dependencies hold, and the keys
  beyond `kind`/`deps` are live: `current_version`, `compatibility_version` and
  `umbrella` become linker options, `reexports` become `-reexport_library` (and must be
  a declared dependency, `E-REEXPORT`), `deps.upward` becomes `-upward_library` (since
  `34ea9f80bd` a Mach-O build refuses it with `E-NOT-BUILT S02`, GAP-66), and
  `install_path` must be absolute. Four new unit tests; the three-target build still
  links.
- GAP-54 **closed**: `forge --root <tree>` works from any directory and the failures carry
  `E-CYCLE`, `E-LAYER`, `E-DEP-UNKNOWN` and `E-ROOT`.
- GAP-56 **closed**: licences match by exact SPDX id, case-insensitively, with `0BSD`
  accepted and the look-alikes (`BSD-4-Clause`, `MIT-0`) refused; three unit tests.
- GAP-40 **partly closed**. This entry records the state at `43757342b4`; the image no
  longer installs Ubuntu's `cargo`, `rustc` or `rustfmt` and no longer builds from the
  `ubuntu:24.04` tag (see the GAP-40 entry above). At the time, `Tools/ci/Containerfile` was missing
  `clang-format-18`, `cargo`, `rustc` and `rustfmt`, which the format gate needs, so the
  image could never have run it; it installs them now and links `clang-format`. The image
  builds from `ubuntu:24.04` and every gate passes inside it: `check-format.sh`,
  `check-spdx.sh`, `check-host-tools.sh` and `Tests/tools/run.sh` (78 passed, 0 failed,
  three consecutive runs). The new `gates-image` CI job builds the same image and runs
  the same gates in it. The current Containerfile was also built here and the whole
  suite ran in that image over this branch: `check-format.sh && Tools/ci/gates.sh
  origin/darwin-clean..HEAD` printed `all gates passed` (exit 0, 91 s), after one real
  catch — the new Mach-O host test was not Stroustrup-formatted, which the format gate
  refused until the file went through the image's `clang-format` 18.1.3. This sandbox
  needed two local accommodations, both outside the Containerfile: its containers filter
  plain HTTP and proxy TLS, so the base image was
  built with `https` sources and the host trust store (`ubuntu:24.04-sandbox`, passed as
  `--build-arg BASE`), and the bind-mounted repo needed `safe.directory`. A CI runner
  with an open network needs neither. Found on the way: the gate scripts treat a
  `git ls-files` failure as "nothing to check" in `check-spdx.sh` and
  `check-host-tools.sh` (both exit 1) but `check-format.sh` printed the error and still
  exited 0 when run against an untrusted mount; the ownership cause is gone in CI.
- BUG-29 **closed** (linker verified): the stage-1 toolchain was built from
  `swiftlang/llvm-project` at `swift-6.4.3-RELEASE`, whose lld refuses every Mach-O input
  (`This version of lld does not support linking for platform macOS`, reproduced by
  linking one object with that `ld64.lld`), so stage 1 could not link a GRAPHYX target.
  The pin is now upstream `llvm/llvm-project` at `llvmorg-21.1.6` and the tree builds
  `X86;AArch64;RISCV` (ADR-31). The lld-only target of the new cache entry links
  `x86_64` Mach-O (`file` reports a Mach-O executable, exit 0) and RISCV codegen
  compiles. The full upstream stage-1 install then completed (`stage1 verify OK:
  a72995bd…c4c77f`, clang 21.1.6, exit 0): its `bin/clang -print-targets` lists
  `riscv64`, `riscv32`, `aarch64` and `x86-64`, and its `bin/ld64.lld` links an x86_64
  Mach-O executable (exit 0).
- GAP-55 **partial** (verify defect fixed). `stage1.sh --verify` could never pass: the
  build recorded `sha256sum clang clang++ …` (11 names) while verify recomputed
  `sha256sum ./*` from inside `bin/`, so the fresh list carried the `./` prefix and
  four extra files (`clang-21`, `clang-cl`, `clang-cpp`, `llvm-objcopy`). The first real
  run failed on that alone. Both sides now call `Tools/toolchain/llvm/hash-tools.sh`,
  which owns the tool list; it prints one line per tool and does not depend on the
  working directory. Checked on the two existing builds of `a72995bd…`: the recorded
  `tools.sha256` and the hash list of the independent `--verify` rebuild diff empty, so
  the stage-1 tools are byte-reproducible. Seven host-tool tests cover the helper
  (`Tests/tools/run.sh`, 52 passed). A second defect showed up on the next run: with a
  cold cache the verify block went straight to the rebuild and reported a missing
  `tools.sha256` as a hash mismatch, after ninety minutes of compiling; it now refuses
  at once with "not built … run `forge bootstrap` first" (checked: exit 1 in under a
  second, no rebuild), and `hash-tools.sh` is part of the cache key because it decides
  what the recorded hashes cover. The `--verify` run under key `af8a5c44…` then
  completed end to end: the install built and stamped the key, `--verify` rebuilt it
  into `build/toolchain/af8a5c44…/.verify.<pid>`, the two `tools.sha256` lists diffed
  empty, and the re-hashed installed binaries passed `sha256sum -c` (job
  `stage1-build-verify`, exit 0, `stage1 verify OK: af8a5c44…`, clang 21.1.6).
  Since then the key moved to `llvm/key.sh`, which hashes the host cmake, ninja and
  clang versions along with the scripts, and the tool set gained `llvm-objdump`,
  `llvm-lipo` and `dsymutil` with `-ffile-prefix-map`. Key `04c9139e…` then reproduced
  the same way under the 14-tool list: the install built and stamped the key,
  `--verify` rebuilt it into `build/toolchain/04c9139e…/.verify.<pid>`, the two
  `tools.sha256` lists diffed empty, and the rebuilt tools re-hashed clean (job
  `stage1-key04`, exit 0, `stage1 verify OK: 04c9139e…`, clang 21.1.6). Stage-1 still
  did not build `libclang`, byacc, patchseries, mkfat or elf2pe at that point (the build
  tools are a separate component now, GAP-55 above). BUG-29 was the reason the
  earlier pass proved nothing about linking; ADR-31 changes the source tree.
- GAP-59 **closed** (ADR-32): the stray `Tools/mig-mvtmp/` and
  `Apps/.tmp_bad_manifest` are gone, every commit since the restructure has a subject of
  72 characters or fewer with a lowercase scope, and ROADMAP.md 1.4 requires a merge
  commit to name its score. `Tools/ci/check-commit-subjects.sh` enforces the rules on every commit after the baseline `5112c72bc` and skips what came
  before, and four host-tool cases cover it.
- GAP-32 **closed**: `Docs/DESIGN.md` names only files that exist (`Docs/design/`,
  `Docs/design/DECISIONS.md`, `Tools/ci/check-spdx.sh`, `forge audit licenses`); four
  host-tool cases fail if a retired path returns. `Tests/perf/` and `Tests/kpi/` are
  marked planned-W2 where they appear.
- GAP-40 **CI evidence**: run 46171816559 (workflow `ci`, head `dc9c4350f6`) is green.
  Its `gates in the pinned image` job built `Tools/ci/Containerfile` on the runner and
  ran `Tools/ci/gates.sh` over the push, printing its twenty-one gate headings —
  "Rust is the version rust-toolchain.toml names", stage-1 build tools, script lint,
  host-tool/SPDX/format/commit-subject, host-tool tests, the malformed-Mach-O loader
  case, `forge` build and lints, the exit-3 checks, `forge vendors check`, the S02 Mach-O
  assertion, the licence audit and negative fixtures, and the mig patch series plus its
  smoke and the xnuhook plan — then `all gates passed`. Its `boot smokes in the pinned
  image (QEMU TCG)` job ran `smoke.sh`, `smoke-macho.sh`, `smoke-arm64.sh` and
  `smoke-riscv64.sh` under `bash -eu` and exited success, so all four booted. The merge
  that put the gates there, `343c99a766`, passed `ci` (46171113753) and
  `stage1-buildtools` (46171113751). What that run did not cover, GNU binutils in the
  image and stage-1 builds in CI, has since been closed (GAP-40 entry above, run
  CI run 46330253714 at
  `ad335f6fc7`: `InstalledDir: /src/build/toolchain/76b9aace…/bin`, `all gates passed`).
- The mig golden-output comparison is `forge test mig` (S02, `Tests/fixtures/mig/test.toml`,
  which runs `Tools/mig/tests/run.sh` on the stage-1 mig): `golden.sh` runs mig over each
  `Tests/fixtures/mig/*.defs` and diffs the header, user and server sources against
  `Tests/fixtures/mig/golden/`, and fails when mig writes anything to stderr; the
  `-arch` and `-MD` tests follow. `gates.sh` reaches it once, through `forge test`. The
  re-score at `4abc2bd7dd` (7/10) found that only `trivial.defs` was compared, so a
  scanner that mapped `Dealloc` to `flNotDealloc`, or `MACH_MSG_TYPE_MOVE_SEND` to
  another disposition, still passed. `keywords.defs` and `kernel.defs` now use every
  keyword of `Tools/mig/scanner/lexxer.c` where it changes a stub (all but
  PointerToIfNot, BUG-34, and the unused `~`, `<`, `>`); their goldens match the output
  of a migcom built with flex from `lexxer.l` except the version line. Each of those
  two mutations, and a mig that adds a warning to correct stubs, passes the old
  `golden.sh` (exit 0) and fails the new one (exit 1). The new one also fails when any
  keyword of the table but the four left out is renamed, when any flag is mapped to
  another flag, and when the number of any port disposition, of `POLYMORPHIC` or of
  `MACH_MSG_TYPE_INTEGER_32` is mapped to `MACH_MSG_TYPE_INTEGER_16` or `_32`. Mapping
  the number of `UNSTRUCTURED`, `BIT`, `BOOLEAN`, `INTEGER_8`, `INTEGER_16`,
  `INTEGER_64`, `REAL_32`, `REAL_64`, `CHAR`, `BYTE` or `PORT_NAME` to `INTEGER_16` or
  `INTEGER_32` passes: migcom writes no data type number into a stub, so those remaps
  are equivalent and no golden can see them.
  `Tools/mig/build.sh` takes a required `--out` and refuses a non-empty `<out>/work`
  instead of emptying it; `Tests/tools/run.sh` (`test_mig_out`) checks both, and on the
  old script fails 2 of its 4 checks. The mig tests write to a new `build/mig-*`
  directory (`--work`), not to `/tmp`. The stage-1 build tools delete nothing either:
  `Tools/toolchain/buildtools.sh` builds and verifies in a new
  `build/toolchain/buildtools-runs/` directory, moves a finished build into its cache
  entry, and refuses an entry without a complete build instead of removing it;
  `buildtools/build.sh` refuses a used install or object directory. `Tests/tools/run.sh`
  checks both refusals, which the old scripts fail.
- migcom compiles without warnings. CI printed six for every mig build (a blank after a
  line continuation in `server.c`, and five variables set and never read in `server.c`
  and `user.c`); `Tools/mig/patches/05-migcom-clang-warnings.patch` removes them and
  `Tools/mig/build.sh` compiles with `-Werror`. The mig step of
  CI run 46278541384 applies all six patches
  and prints no compiler warning, and the build-tools build and `--verify` in
  CI run 46278541439 print none either.
- App-runtime seed **landed, not yet scored** (ADR-42; AR-0 of
  [14-app-runtime.md](design/archive/14-app-runtime.md)): six components enter the tree —
  `Libraries/libSystem` (the only header a framework may include),
  `Frameworks/CoreGraphics`, `Frameworks/CoreText`, `Frameworks/AppKit`,
  `Frameworks/Foundation` (the `NSEdgeInsets` pair of B-F1, [15-foundation.md](design/archive/15-foundation.md))
  and the `Tests/apps/ui-runtime` proof app — every one `state = "incomplete"` in its manifest.
  Reproduced on the macOS arm64 development host on 2026-12-09:
  `bash Tests/apps/ui-runtime/run-host.sh` prints `ui-runtime: 29 checks passed` and
  writes two frames that `file` reports as PNG 620x468 RGBA; appending
  `#include <stdio.h>` to a framework source makes the same script exit 1 naming
  `stdio.h`; `forge graph` resolves `AppKit -> CoreGraphics, CoreText, libSystem`,
  `CoreText -> CoreGraphics, libSystem` and `CoreGraphics -> libSystem` with no
  `E-LAYER`; `forge test ui-runtime` prints `1 passed, 0 failed`. The loader's Mach-O host
  test now builds on a development Mac (`-fuse-ld=lld` only where that linker exists,
  and `-arch x86_64` on an arm64 host) and prints `macho parse tests: 14 passed, 0
  failed`. None of it has an independent score yet, and the arm64 Mach-O hand-off stays
  WP1.2 (BUG-06).
- **Superseded by ADR-161: no `darwin` branch code is in the tree or may enter it, and the
  adopted Foundation is gone. Kept as history.** App-runtime sourcing was decided (ADR-43; §4.2 of
  [14-app-runtime.md](design/archive/14-app-runtime.md)): the owner chose the MIT plus APSL-2.0 line,
  so the `darwin` branch's MIT frameworks are adopted file by file and its APSL-2.0
  directories (`CoreFoundation`, `CFNetwork`, `DirectoryService`, `OpenDirectory`) are
  admissible on ADR-42's terms; `Security/` and the bundled fontconfig, gettext-tiny,
  libxml2 and freetype trees stay out. Measured on `origin/darwin` at `b11ffb453d` on
  2026-12-09: 24 directories, 6,827 source files; the four APSL-2.0 directories each
  carry `APPLE_LICENSE` with APSL Version 2.0, and `CoreFoundation`'s 77 Apple-copyright
  files make it ABI evidence rather than a second implementation. Nothing from the branch
  is in the tree when that decision was recorded. It is now: the three bullets below
  vendored it, pinned it and started building on it.
- Lane B's first three cuts **landed, not yet scored** (ADR-42, ADR-43; §6 of
  [15-foundation.md](design/archive/15-foundation.md)). Reproduced on the macOS arm64 development host
  on 2026-12-09:
  - **B-V, adoption made real.** The three upstream trees are vendored verbatim into
    `Vendor/` — `Vendor/apple-oss/corefoundation`,
    `Vendor/cocotron/foundation`, `Vendor/apple-oss/objc4`, 1,317 files — and
    pinned in `VENDORS` by the tree id `origin/darwin` gives them
    (`0de21562a0`, `6197b7546c`, `553b883e7d`). Read back with a temporary index, each
    staged subtree id equals its source tree id exactly, so the copy is byte-identical
    to upstream without a fetch. The licence audit found no copyleft text in any of the
    three, so no `prune` entry was needed; `runtime/llvm-type_traits.h`
    (Apache-2.0 WITH LLVM-exception) is fingerprinted in `Tools/ci/vendored-licenses.txt`.
    No gate hardcodes a vendored path any more: `check-format.sh` and
    `check-host-tools.sh` read them from `VENDORS` through `Tools/ci/vendors.sh`, and
    `host tool gate OK: 217 files scanned` is the same verdict it gave before 1,317
    files arrived.
  - **B-A, the messengers.** `Foundation/objc4/asm/` holds the arm64 and x86_64
    substrates derived from objc4's `Messengers.subproj` (APSL-2.0 notice kept, deltas
    in the file header) and a riscv64 substrate upstream does not have, written for the
    RISC-V calling convention. `Tools/ci/check-arch.sh` assembles all three, reads the
    container back (Mach-O cputype for arm64/x86_64, `e_machine 0xf3` for
    `riscv64-graphyx-elf`) and proves `objc_msgSend` is defined and exported with a
    relocatable link probe rather than `nm`, which the host-tool gate bans as binutils.
    It prints `asm ok:` once per architecture and `arch gate: OK`.
    The gate has since gained a **link stage** (ADR-46): all of an architecture's
    objects are linked together against a seam stub and the leftover undefined symbols
    must be framework cross-references only; a planted out-of-seam call fails naming
    the symbol, and the first run caught riscv64 objects compiled for the soft-float
    ABI (no `-march=rv64gc`) that could never link with the substrate.
  - **B-CF, the string substrate.** `Frameworks/CoreFoundation` implements `CFString`
    over the `__DATA,__cfstring` ABI compilers actually emit — the 8-bit `0x7c8` form
    and the UTF-16 `0x7d0` form — with `_Static_assert`s pinning the 32-byte layout, and
    `Frameworks/Foundation/src/NSString.c` defines `__CFConstantStringClassReference`
    strongly (CoreFoundation defines it weakly) with `NSStringClass` as its
    superclass, plus `NSDebugDescriptionErrorKey` and `NSKeyedArchiveRootObjectKey` as
    real constant-string objects. `Tests/apps/cf-string` compiles a real Objective-C
    translation unit with clang, links it against our objects with no Apple libobjc, and
    prints `cf-string: 23 checks passed`.
  - The layout gate is alive again: `Tools/ci/check-layout.sh` used associative arrays,
    so on macOS's bash 3.2 it stopped at its first lookup and exited 0 having checked
    nothing. It is rewritten without them (`layout gate: OK`), `Tools/ci/layout.txt` and
    SYSTEM-DESIGN §3.2 now declare the tree as built (`Frameworks` and its five
    components, `Foundation/libSystem`, `Foundation/objc4`, `Tools/fetch`), and a
    planted `Stray/` directory in a throwaway copy makes it exit 1 naming that path.
  - `bash Tools/ci/check-quality.sh` prints `score: 10/10 (pass at 9)` and
    `quality gate: OK` on this tree after `--record` took the new size and compile
    numbers (compile p95 69 ms over 11 files, ui-runtime binary 114712 bytes), and
    `ui-runtime: 29 checks passed`, `format gate: OK`, `SPDX gate: OK` are unchanged.
  Still open for lane B: the ~54 remaining `NSString *const` fills wait on
    `__NSCFString`; the objc4 cache/class-table adoption is unwritten; no riscv64
    substrate has been executed, only assembled and linked.

### Moved to W1

These items were found or left open by the W0 lanes. None is a section 6 W0 criterion;
each is W1 work and stays open in its own entry until then.

- Upward links (GAP-66, ADR-38): `Tests/forge/upward-link` must link with
  `LC_LOAD_UPWARD_DYLIB` once Apple `ld64` is in stage 1 (WP1.4a) and producers' `.tbd`
  stubs are staged before their dependents link.
- S12 signing (WP1.11) is half done: `forge codesign` writes and checks the ad-hoc
  signature the kernel will read, and `Kernel/patches/trustcache-api` adds
  `TrustCache/API.h` to the kernel build with the types, enum order and the
  `trustCacheInitializeRuntime` signature that `trust_caches.h`, `pmap_cs.h`,
  `amfi.h` and `kern_trustcache.c` read (`Tests/host/trustcache-api` applies the
  patch and compiles the header), but the `img4`/AMFI interfaces and their
  registration from `Kernel/port/common/` before `trust_cache_runtime_init` are
  still open, so XNU does not yet accept an ad-hoc-signed binary at boot.
- Boot through forge (S04 "Build and test", with WP1.12's `forge image` and `Tests/images/`):
  manifests for the loader, test kernels, `mkfat`, `elf2pe` and `mkkernel`, `forge image`
  for the ESP, and `forge test boot-smoke` for both architectures; `Boot/build.sh` and
  `Tests/boot/smoke*.sh` do this until then.
- `Boot/loader`: the device tree, `Revision` 1, the command line,
  `SetVirtualAddressMap` and loader data inside `ksize` (BUG-05, BUG-25, WP1.1). The
  device tree and the command line landed (`f31fd1b18d`): the loader builds root,
  `/chosen` and `/cpus/cpu@0`, points `deviceTreeP`/`Length` at it, and the test
  kernel walks it as XNU does, reporting `TESTKERNEL dt-ok nodes=4 props=9` before
  `handoff-ok` on x86_64 and arm64 (`Tests/boot/smoke.sh`,
  `Tests/boot/smoke-arm64.sh`, exit 0). `Revision` 1 lands on x86_64 and stays 0 on
  riscv64, and loader data lands inside `ksize` (`fc8309b3ab`, `ef9a22498e`): the
  loader allocates its arena just past the kernel image and reports
  `ksize = arena + arena_size - kaddr`, so the test kernel's
  `[kaddr, kaddr + ksize)` check sees loader memory for the whole range. The arena's
  memory type differs by arch for the same reason: x86_64 XNU folds loader data into
  usable memory (`Kernel/xnu/osfmk/i386/i386_vm_init.c:506`) and so gets
  `EfiRuntimeServicesData`, while arm64 keeps the arena through `topOfKernelData` and
  gets `EfiLoaderData`, because this EDK2 refuses a fixed-address
  `EfiRuntimeServicesData` allocation (`Boot/loader/main.c`, the `arena_type` block;
  the refusal is `0x800000000000000e` in the lane's first arm64 smoke). The test kernel
  accepts both loader and runtime-services types in `map_covers`, so the smoke keeps
  failing on a loader that adds to `ksize` without covering it. Still open:
  `SetVirtualAddressMap` and the runtime-services fields. The command line is real:
  firmware `LoadOptions`, else the `boot-args=` line of `\boot.cfg` on the ESP, else
  `bootline w1-harness debug=0x14e` (`Boot/loader/cmdline.c`);
  `Tests/boot/cmdline.sh` is 26 checks and the x86_64 smoke boots a config file's
  `debug=0x800` line through to the kernel's `TESTKERNEL cmdline` echo.
  The
  arm64 `boot_args` layout is modelled on `Kernel/xnu/pexpert/pexpert/arm64/boot.h` and pinned
  by `Tests/boot/boot_args_layout.c` (`fc8309b3ab`), and the hand-off now fills it
  (`ef9a22498e`): `physBase` from the image's load address, `virtBase` from its link
  VA (recorded by the ELF and Mach-O parsers as `base_vaddr`), `memSize` and
  `memSizeActual` from the firmware map up to the top of usable memory,
  `topOfKernelData` at the end of the arena, and a `deviceTreeP` in the kernel's own
  virtual range (S04). `Tests/boot/smoke-arm64.sh` prints
  `TESTKERNEL fields=revision-version-physbase-memsize-topofkerneldata-dt` and
  `dt-ok nodes=4 props=9`, exit 0, and `Boot/expect-probe.sh` now takes the arch's
  `fields` line as its third argument so the two arches can share one expectation
  (`Boot/run.sh`, `Boot/run-arm64.sh` and `Boot/run-riscv64.sh` pass their own; x86_64
  and riscv64 share the x86 layout). CI run
  CI run 46918712190 on `c3d43e5d5f` is green:
  `gates in the pinned image` success and `boot smokes in the pinned image (QEMU TCG)`
  success.
  `macho_phys` has the arm64 rule since `ea98bbcfeb` (`PA = VA − 0xfffffe0000000000`,
  the kernel's `VM_MIN_KERNEL_ADDRESS`, so the link address `0xfffffe0007004000` lands at
  PA `0x7004000`, bounded below 4 GB): checked by `Tests/boot/macho-parse.c` on any host
  (30 passed, 0 failed), but an arm64 Mach-O kernel has not been booted end to end;
  it has now, since `0b9b2f2b2f`: `mkkernel` accepts an arm64 `MH_EXECUTE` and writes an
  `ARM_THREAD_STATE64` `LC_UNIXTHREAD` (flavor 6, 68 words, pc at word 32), and
  `Tests/boot/smoke-macho-arm64.sh` boots that kernel under `qemu-system-aarch64 -M virt`,
  printing `boot probe: hand-off validated` and
  `smoke-macho-arm64: arm64 Mach-O LC_UNIXTHREAD kernel booted (pc 0xfffffe0040200b70)`,
  exit 0, after `llvm-objdump --macho --private-headers` confirms the thread state; the
  x86_64 `Tests/boot/smoke-macho.sh` still passes;
  `pciConfigSpace` is filled on x86_64 since `f14cbf87c5` (`Boot/loader/acpi.c`): the UEFI
  configuration table names the RSDP, the XSDT (or the ACPI 1.0 RSDT) names MCFG, and every
  table is checksummed and length-bounded before it is read. `Tests/boot/acpi-mcfg.sh` covers
  11 host cases (segment 0 preferred, inverted bus range, zero base, truncated allocation, bad
  RSDP and MCFG checksums, RSDT fallback); the x86 smoke prints
  `LOADER pci 0x00000000e0000000 0x00000000 0x000000ff` (q35's ECAM window) and the test
  kernel panics `bootargs-pci-window-missing` when the window is zero (that arm was not run
  with the fill disabled); the arm64 layout has no such field. The platform-kext R1
  experiment (`CHECK madt-cpus`) showed XNU's early `PHYSMAP_PTOV(efiSystemTable)` read
  saw an empty window page; the loader now copies the post-SVAM EFI system table and
  configuration table array into the window's physical pages and stages the whole arena
  through `arena.end`. The x86_64 tree carries `compatible = ACPI,graphyx,vm` and an
  `/options` node without `/cpus`; the test kernel reports `DTREE compatible=...
  options=1` and `CHECK madt-cpus=...` (1 under `-smp 1`, 4 under `-smp 4`) and
  `Tests/boot/smoke-xnu-handoff.sh` checks both. The loader loads
  `\system\ramdisk.dmg` (else `\ramdisk.dmg`) straight into a page-aligned arena slot
  above the memory map (`struct boot_arena.ramdisk`), reports it as `RAMDisk` in
  `/chosen/memory-map` as two UInt32s (x86_64), and `Boot/image.sh --ramdisk` and
  `Boot/run-xnu.sh --ramdisk` put it on the ESP (`SYSTEM/RAMDISK.DMG`) and add
  `rd=md0`; `Tests/boot/handoff-units.sh` and the x86_64 test-kernel smoke cover it.
  Still open: `\system\kernelcache` on the ESP, arm64 `RAMDisk` (no arm64 memory-map
  producer until the FDT conversion) and the window from `cli` to the kernel's own IDT
  in which the firmware's 64-bit IDT is still loaded, so an NMI there would fault
  (BUG-03).
- forge's compile rule for the kernel: `Tools/forge/src/flags.rs` now passes
  `-nostdlibinc` for every Mach-O target and keeps `-nostdinc` only for the ELF
  test kernel, so clang's own headers stay reachable the way XNU's
  `EXTERNAL_HEADERS/stdarg.h` and `#include_next` expect. Measured on
  `Kernel/xnu/libkern/mkext.c` with no SDK present: under `-nostdinc` it stops at
  `fatal error: 'stdint.h' file not found`, under `-nostdlibinc` it reads
  `stdint.h` from clang and stops one header later at `string.h`, which needs the
  stage-1 SDK. `cargo test` reports 170 passed, 0 failed.
- `Tools/xnuhook` (WP1.5, exported header layout): the hook now lays out
  `EXPORT_HDRS`, XNU's export step, for the directories in `exporthdrs::DIRS`
  (`osfmk/libsa` today). `src/exporthdrs.rs` evaluates that directory's Makefile
  (`=`, `:=`, `?=`, `+=`, `export`, continuations, comments, `ifeq`/`ifneq`/
  `ifdef`/`ifndef`/`else`/`endif`, and `sort`, `strip`, `filter`, `filter-out`,
  `empty`, `wildcard`), seeds `PLATFORM=MacOSX` and the target's
  `CURRENT_ARCH_CONFIG`, and plans one `xnuhook --export <header>
  <out>/EXPORT_HDRS/osfmk/<name>` edge per header the Makefile lists.
  `osfmk/libsa/string.h` is the file `libkern/mkext.c` stops at: with the layout
  on the include path `clang -H` resolves `<string.h>` to it, and without it to
  the C library's header. `exporthdrs::EXTRA_MI` adds `osfmk/libsa/stdlib.h` as
  `<stdlib.h>`, which byacc's skeleton includes for `malloc`, `realloc` and
  `free`; no Makefile lists it, so the layout carries it rather than the vendored
  tree. A construct the evaluator does not model, a generated
  (mig) export list, or a listed header the directory does not hold is refused
  with `E-HOOK-EXPORT` rather than planned into a layout nothing can compile.
  Checks: `cargo test` 20 + 4 + 6 passed (including the `clang -H` resolution of
  both headers, and `<stdlib.h>` as `file not found` under `-nostdlibinc` without
  the layout), `clippy -D warnings` clean under 1.97.0, the format, SPDX,
  host-tool and commit-subject gates OK, and
  `forge build xnu -t arm64-graphyx` runs the export edges and writes
  `build/arm64-graphyx/xnu/EXPORT_HDRS/osfmk/{string,stdlib}.h` before
  `E-NOT-BUILT S05` (exit 3). The plan now lays `bsd/sys` out beside it: a
  parser compiled against that layout resolves `<sys/cdefs.h>` to
  `EXPORT_HDRS/bsd/sys/cdefs.h` (measured with the exported files and clang
  `-H`, and by `cargo test`'s `clang_resolves_sys_cdefs_h_through_the_layout`)
  and then stops at `bsd/sys/cdefs.h:947`, `'sys/_symbol_aliasing.h' file not
  found` — a generated header (`bsd/sys/Makefile:284,350`), another GAP-41
  generator.
  Still open: the rest of `EXPINC_SUBDIRS`, whose Makefiles' conditionals are
  not modelled yet.
- `Tools/xnuhook`: the blockers to compiling the two byacc parsers, listed in its
  README: `meta_features.h` from `xnu-config`, arm64 CPU and board defines, iig's
  `DriverKit/OSObject.h`, the generated `bsd/sys/_symbol_aliasing.h` and the
  rest of the exported header layout — the mig headers of `osfmk/mach/*.defs`
  are planned now (see the mig entry below). `bsd/sys` is laid out; the generated XML parser
  compiled against the layout now resolves `<sys/cdefs.h>` and stops at
  `bsd/sys/cdefs.h:947`, `'sys/_symbol_aliasing.h' file not found`, a header
  `bsd/sys/make_symbol_aliasing.sh` generates for the install tree (GAP-41).
  That script takes the SDK root and exits without
  `$(SDKROOT)/usr/local/libexec/availability.pl`, because all it emits is a
  version-gated list of `__DARWIN_ALIAS_STARTING_{MAC,IPHONE}_*` macros built
  from `availability.pl --macosx`/`--ios`; the tree carries no
  `availability.pl`, so this header needs a GRAPHYX-owned version list first
  and cannot be closed as a mechanical step.
  The skeleton's `<stdlib.h>` is
  laid out, the `realloc` macro clash is closed in byacc's patch series (S02),
  and the XML grammar's `yyerror` macro is not a blocker: the same pattern
  generates and compiles under the vendored byacc. The
  `iokit/System` copy of the XML parser is a System.framework private header that
  the installhdrs plan stages through `unifdef` with configure's flags (W1).
- `Tools/xnuhook` (WP1.5, mig over the kernel's `.defs`): the hook plans mig's
  three runs per interface for the 37 `osfmk/mach/*.defs` that
  `osfmk/mach/Makefile` lists (user header, `*User.c` and `*Server.c`, then the
  server header), with the kernel's own definitions from `MakeInc.def:157`
  beside the `mach_msg2` flags of `MakeInc.def:1246-1259`. Measured on
  `forge build xnu -t arm64-graphyx` with the stage-1 `bin` on `PATH`, which is
  what `Tools/ci/gates.sh:58` already does: 273 planned steps, 74 mig runs, all
  74 exit 0 and write `out/mach/{task,vm_map,upl,vfs_nspace,...}{.h,User.c,
  Server.c,_server.h}`. `KERNEL_PRIVATE` is what opens those interfaces:
  without it `upl.defs:79` stops at "type `upl_t` not defined", because `upl_t`
  lives inside `#ifdef KERNEL_PRIVATE` in `mach_types.defs:85-90`. Checks:
  `cargo test` 24 + 5 + 6 passed with `STAGE1_MIG` set, including a run that reads
  `upl_t` out of the generated `upl.h`. Still open in `Tools/xnuhook`:
  `configure`'s `unifdef` copies and doconf's MASTER selection, the syscall and
  libsyscall generators, `version.c`, and the compile and link edges — each is a
  stub module today, so `forge build xnu` still reports `274 step(s)` and
  `links nothing` (the plan's link edges are still stubs).
- `Tools/xnuhook/src/configure.rs` (WP1.5, `do_build_setup`): plans
  `bsd/sys/make_posix_availability.sh <out>/bsd/sys/_posix_availability.h`, the
  one generator in `bsd/sys/Makefile:353` that hard-codes its POSIX values and
  needs no SDK. Measured on `forge build xnu -t arm64-graphyx`: the step runs and
  writes a 2905-byte `_posix_availability.h` carrying the 200809 entry that
  `bsd/sys/cdefs.h:1017` includes. `_symbol_aliasing.h` stays unplanned on
  purpose (its generator exits without the SDK's `availability.pl`). Checks:
  `cargo test` 26 + 5 + 6 passed, including a run of the planned edge and one
  that fails if an aliasing edge is planned.
- `Tools/iig` (WP1.9): the generator is C++17 on libclang's C API (ADR-61), replacing
  the Rust one that only handled the user-side `#if` conditions. It parses all 19
  inputs (18 `Kernel/xnu/iokit/DriverKit/*.iig` and
  `Kernel/xnu/iokit/Tests/TestServices/TestDextRematch.iig`) with `-D__IIG=1` and 0
  clang errors, and writes `<stem>.h` plus `<stem>.iig.cpp`: message ids from one FNV-1a
  function, `_Args`/`_Msg`/`_Rpl` macros and structs, `C_Methods`/`C_KernelMethods`, a
  `Dispatch` per class, and a class body only where the kernel does not declare the class
  itself (a class whose input includes the kernel's own header, or whose
  `@iig implementation` body names it, gets macros only: OSObject, IOService,
  IOUserClient, IOMemoryDescriptor, IOMemoryMap, IOBufferMemoryDescriptor, IODMACommand,
  IOExtensiblePaniclog, IOUserServer, TestDextRematch). `IIG=<tool> make exporthdrs`
  installs all 18 generated headers under `obj/EXPORT_HDRS/iokit/DriverKit` with 0
  errors. `Tests/iig/golden.sh` regenerates all 38 files twice, requires the two runs to
  agree byte for byte and to match `Tests/iig/golden/`; `Tests/iig/model/` holds the 19
  `--dump-model` snapshots, and `Tests/iig/driverkit-headers.sh` compiles each of the 18
  headers and its `.iig.cpp` in kernel mode against the exported tree (18/18, 0 errors)
  and checks the OSClassDescription table's designators against the kernel's struct.
  Measured 2026-12-15 with `make -k -j8` under the ADR-60 GNU make recipe, RELEASE
  (runs `impl-r1`/`impl-r2` under `.scratch/xnu-make/w12/`, same `CFLAGS_EXTRA` recipe
  as the 2026-12-14 runs below): x86_64 before the generator, 915 `.o`, 3 `.cpo`
  (0 iokit), 95 errors, 22 of them `DriverKit/OSObject.h file not found`; after, 904
  `.o`, 119 `.cpo` (94 iokit), 103 errors and none in iokit. arm64: before, 880 `.o`,
  3 `.cpo`, 94 errors, 22 not-found; after, 881 `.o`, 120 `.cpo` (95 iokit), 94 errors,
  none in iokit. iokit compiles 0-error on both arches. An earlier 2026-12-14 measurement
  (`w2iig26`/`w2iig27`) reported 90 `_Impl`-mismatch errors and 105 total (x86_64); those
  headers had been seeded before the array-cast and kernel-typedef generator fixes and
  were stale — with the current generator the mismatch class is zero. Still open: iokit
  and libsa are not green, and iokit's 0 is with `iokit_cpo=94` of ~95 units (libsa
  compiles one; x86_64 now links `kernel.unstripped`, arm64 still does not link). The two
  `IOUserServer.cpp` REPLY-method errors from the 2026-12-14 run are fixed in the
  generator: the kernel-side dispatch form of a REPLY method now returns `kern_return_t`
  when the source spells `void` (`IOUserServer.cpp:1712`), and the `CreateAction<M>`
  factory per kernel `TYPE` method is now emitted (`OSAction.h:55-66`'s rule;
  `IOUserServer.cpp:6592` `CreateActionKernelCompletion`). The other 103 errors are
  outside iokit: the corecrypto include shadowing described above, the 6 headers the
  tree does not carry, and their knock-on uses.
- GNU ld in cmake's compiler-identification and `--help` probes of the stage-1 LLVM
  configure in the stage0 image (ADR-35, GAP-40); fixed with the next change to an LLVM
  input, since any such change costs a cold LLVM build.
- BUG-34: migcom crashes on a `PointerToIfNot` argument; no XNU `.defs` uses it, and
  `Tests/fixtures/mig/keywords.defs` leaves it out until migcom is fixed.
- WP1.10, the loader side: `parse_macho` accepts `MH_FILESET`, walks the
  collection's `LC_FILESET_ENTRY` commands, and parses the member whose entry id is
  exactly `com.apple.kernel` (XNU's `KERNEL_LIB`, `libkern/c++/OSKext.cpp:209`). Member
  segments keep the collection's absolute file offsets, which is how XNU's own
  `tools/kt-dump/kt-dump.cpp` reads a member's sections, so the parse takes a header
  offset rather than a slice. A collection with no kernel member, an id that only
  starts with `com.apple.kernel`, an entry pointing past the file, a nested collection
  and a member segment that runs past the file are each refused. Verified:
  `Tests/boot/macho-parse.sh` prints `macho parse tests: 36 passed, 0 failed` (six of
  them the collection cases; the loader before this change refused any filetype but
  `MH_EXECUTE`, `macho.c:83` at `0fe14f3f7d`, so a collection could not parse, and
  that old-loader run was not repeated here), and
  `Tests/boot/smoke.sh` and `Tests/boot/smoke-macho.sh` still boot their kernels
  (exit 0); the writer is in the WP1.10 tool entry below.
- Bare x86_64 kernel boot (wave 2, lane A): two patchseries let an `MH_EXECUTE` kernel
  built by host clang reach the platform probe without a collection.
  `x86-bare-kernel-kalloc-type` takes the KCGEN path of `kalloc_type_view_parse`
  when the format is bare; `kalloc-type-empty-budget` guards the type zone budget
  against the zero non-data views the `kalloc-type-host-clang` emulation produces
  (every view is data-only because the emulated summary is 0).
  Verified with LLVM 21.1.6 and the real libcc_kext (lane 0's fix, no scratch
  archive) at `.scratch/wt-lanea/.scratch/kernel/x86-lanea-1`: `Kernel/make.sh x86_64`
  printed `1065 units compiled, 0 failed, make exit 0`; `link-facts.txt` reports
  `filetype MH_MAGIC_64  X86_64        ALL  0x00     EXECUTE` (`NOUNDEFS PIE`),
  `unixthread 1`, `segment __HIB 0xffffff8000100000`,
  `segment __TEXT 0xffffff8000200000`, `undefined 0` and
  `version Darwin Kernel Version 12377.121.6`; `llvm-nm -u kernel` printed nothing.
  `Tests/boot/smoke-xnu.sh` (QEMU TCG `Skylake-Client`, OVMF) printed
  `Darwin Kernel Version 12377.121.6` and then panicked in `IOPanicPlatform::start`
  with `Unable to find driver for this platform: "ACPI". @IOPlatformExpert.cpp:2365`
  (exit 0). `Boot/mkfat/mkfat.c` caps an input file at the image size rather than
  16 MiB so the 17.9 MB kernel fits on the ESP (`Tests/tools/run.sh` has a >16 MiB
  mkfat case). The gates job checks those link facts and the build's failed count and
  exit status for x86_64 and keeps the stripped kernel with `link-facts.txt` as the
  `xnu-x86_64-kernel` artifact; the boot job downloads it and runs
  `Tests/boot/smoke-xnu.sh`, so xnu is built once.
- WP1.10, the tool side: the `kernelcache` builder writes the collection the loader
  above parses (`Tools/kernelcache/src/main.rs`, moved out of `forge` per ADR-84): the
  kernel is member one under
  `com.apple.kernel`, each member is appended on a 16 KiB boundary, and every
  member's segment and section file offsets are rewritten to the member's place in
  the file, which is the assumption the loader's parse makes. The loader now prints
  `LOADER fileset com.apple.kernel` when it takes that path, so a plain kernel
  cannot pass for a collection. Verified: `cargo test` reports 168 passed, 0 failed
  (two `kernelcache` unit cases pack a kernel and a kext and refuse an ELF, a nested
  collection and a mixed cputype), and `Tests/boot/smoke-kernelcache.sh` (exit 0)
  builds the Mach-O test kernel, wraps it, boots it from the ESP image and prints
  `smoke-kernelcache: collection booted (LOADER image=0x0000000140000000
  handoff32=0x000000007e0ae000)`, with `Tests/boot/smoke-macho.sh` still booting its
  own kernel. The arm64 collection is in too: `Tests/boot/smoke-arm64.sh` (exit 0)
  wraps `testkernel-macho-a64` with the same tool, boots it under AAVMF and prints
  `LOADER fileset com.apple.kernel` and `TESTKERNEL handoff-ok`, so the writer's
  cputype-neutral path and the arm64 fileset walk agree. A collection carrying a
  kext is in as well: `Boot/testkernel/kext.c` is linked with `clang -bundle` as a
  real MH_BUNDLE, `kernelcache` packs it beside the kernel, and the loader now
  walks every entry instead of returning at the kernel, refuses a member that is
  not MH_EXECUTE, MH_BUNDLE or MH_KEXT_BUNDLE, and prints
  `LOADER fileset kexts=0x00000001` and then boots the kernel as before. The
  arm64 collection carries the aarch64 build of the same kext, so both arches
  exercise the kext member.
  `Tests/boot/macho-parse.sh` prints `macho parse tests: 38 passed, 0 failed`
  (the kext is counted; a member that is an MH_DYLIB is refused). Packing that
  kext is what exposed a bug in the writer: it read MH_BUNDLE as 6, which is
  MH_DYLIB, so it would have refused the HFS kext and accepted a dylib. Still
  open: the HFS kext itself (no xnu kext builds yet), and a collection of the
  real XNU kernel.
- GAP-62: manifests for patchseries, mkfat, elf2pe and mig, and for swift and cctools
  when they arrive (ld64's is in, `state = "incomplete"`; see the WP1.4a entry).
  `patchseries` now builds from `Tools/mig/patchseries.c` with
  `clang -O2 -std=gnu11 -Wall -Wextra -Werror`; it has no manifest yet.
- WP1.4a, partial (lane A, `wp/ld64-stage1`): Apple `ld64`/cctools are pinned to the
  `tpoechtrager/cctools-port` branch `1035.1.102-ld64-957.1` at `ef969083ae`, because
  neither `apple-oss-distributions/ld64` nor `cctools` has a Linux build.
  `Tools/toolchain/ld64/fetch.sh` fetches and prunes it (6 autotools files never
  downloaded), `key.sh` hashes the inputs into the cache key, `build.sh` drives the
  compile with ninja instead of autotools, and `manifest.toml` declares the
  component `state = "incomplete"` with no `recipe`, so `forge build` does not try to
  run it. Verified: 36 of the tree's 41 C++ sources compile with
  `-std=gnu++20 -fblocks -O2 -w` and the include set `build.sh` writes (C++20 is
  required: `src/mach_o/ExportsTrie.h` uses `std::span`). Still open: the other five
  (`src/ld/{InputFiles,OutputFile,Resolver}.cpp`, `src/ld/passes/{code_dedup,order}.cpp`)
  and `src/ld/libcodedirectory.c` include `<dispatch/dispatch.h>`, and libdispatch is
  not in Ubuntu's archive (`E: Unable to locate package libdispatch-dev`); `build.sh`
  stops with that message unless `DISPATCH_INCLUDE`/`DISPATCH_LIB` name a tree.
  `libblocksruntime-dev` covers `Snapshot.cpp`'s `<Block.h>`. No object or binary is
  built yet, so the Mach-O and kext links WP1.4a wants, and the upward link that
  replaces GAP-66's `E-NOT-BUILT S02`, are untouched.
- WP1.4a / WP1.6, host libdispatch (lane `wp/libdispatch`): `swift-corelibs-libdispatch`
  is pinned in `VENDORS` at `2017c8a7ed86a201604cec55cd648b725afadab5`
  (`swift-6.4.3-RELEASE`, Apache-2.0 WITH LLVM-exception, provenance in
  `Tools/toolchain/libdispatch/_PROVENANCE`), with `fetch.sh`, `build.sh` and
  `key.sh` beside it. `build.sh` writes the configuration header cmake would and
  compiles 24 objects with clang directly, since cmake and make are denied host
  tools. Verified: `Tools/toolchain/libdispatch/build.sh <tree> <prefix> <obj> 4`
  prints `libdispatch: 24 object(s) -> <prefix>/lib/libdispatch.a` (499,456 bytes),
  and a program using `dispatch_semaphore_create`, `dispatch_async` and a block
  links against it and prints `hello from dispatch` with exit 0. With that library,
  the `wp/ld64-stage1` driver builds `ld64` (41 C++ objects plus 12 C objects) and
  `ld64 -arch x86_64 -static -e _main` produces a `Mach-O 64-bit x86_64 executable`
  from a clang object, while `ld64 -arch x86_64 -kext` produces a
  `Mach-O 64-bit x86_64 kext bundle` (flags `<NOUNDEFS|DYLDLINK|TWOLEVEL>`) from a
  `-fapple-kext` object. That is WP1.4a's link criterion met by hand. Still open:
  wiring the pair into a cache entry, the kext bundle link inside `forge`, and
  `Tests/forge/upward-link` (GAP-66).
- WP1.5, measured (lane `wp/w1-kernel-link`): with the stage-1 build tools on
  `PATH` (`byacc`, `unifdef`, `mig`), `forge build xnu -t arm64-graphyx` runs 280
  planned steps — the header exports, the two byacc grammars, the configure
  script and one pair of mig runs per kernel interface — and stops at
  `E-NOT-BUILT S05: … ran 280 step(s) and links nothing (state = "incomplete")`.
  The mig step is live: it read only the kernel lists before, so the user-side
  headers were never written, and `mach/mach_interface.h`'s
  `<mach/clock_priv.h>`, `<mach/notify_server.h>` and
  `<mach/mach_voucher_attr_control.h>` did not exist; all three are generated
  now (`Tools/xnuhook/src/migdefs.rs`, `stems`).
  With those headers in place, `libkern` compiles: 69 of its 78 `.c` sources
  produce an arm64 Mach-O object with the kernel defines
  (`-DAPPLE -DKERNEL -DKERNEL_PRIVATE -DXNU_KERNEL_PRIVATE -DPRIVATE
  -DARM64_BOARD_CONFIG_VMAPPLE`) and the include roots above. The nine that do
  not are named holes, not flag problems: `libkern/amfi/amfi.c` stops on
  `EXTERNAL_HEADERS/CoreEntitlements/EntitlementsPriv.h:18`'s private-API
  guard; `libkern/kxld/WKdmCompress.c` and `WKdmDecompress.c` want `WKdm.h`;
  `libkern/os/log.c` wants `os/firehose_buffer_private.h`; four
  `libkern/kxld/tests/` programs are host tests that want `stdio.h` and
  `assert.h`; all five are in the tree's prune list, so they are a source
  decision (S13). `osfmk` compiled nothing until its option headers existed:
  `kern/assert.h:75` includes `<mach_assert.h>` under `MACH_KERNEL_PRIVATE` and
  `bsd/conf/Makefile.template:41` force-includes `meta_features.h`, both written
  by `SETUP/config/mkheaders.c`. That step is now the hook's
  (`Tools/xnuhook/src/features.rs`, `xnuhook --doconf`): one edge per component
  in `MakeInc.def:78`, each writing `<out>/config/<component>/config.<SYS>_<CPU>`,
  that component's option headers and its `meta_features.h`. Measured on
  `arm64` `RELEASE`: 17 headers for `osfmk` and `mach_assert.h` reads
  `#define MACH_ASSERT 0`; the same run with `DEVELOPMENT` reads
  `#define MACH_ASSERT 1`, so the attribute expansion really selects. With the
  headers in place `osfmk/kern/ast.c` gets past `mach_assert.h` and stops on the
  include roots, one named header at a time: `<string.h>` needs
  `-I<src>/osfmk/libsa`; `<machine/types.h>` is not in the tree at all (only
  `bsd/machine/types.h` and `osfmk/libsa/machine/types.h` exist), so `-I<src>/bsd`
  is what makes it resolve; `<mach/task.h>` is the mig output, so its parent
  `<out>` has to be on the path; and with those roots plus
  `-nostdlibinc` the file reaches two names nothing in the tree defines,
  `thread_urgency_t` (`osfmk/kern/machine.h:130`) and `CPMU_PMC_COUNT`
  (`osfmk/arm64/cpc_arm64.h:48`). Both come from the SDK's kernel headers:
  `MakeInc.def:1231` supplies them as `-I$(SDKROOT)/usr/local/include/kernel`
  and `-I$(KDKROOT)/$(KPINCDIR)`, and GRAPHYX has no copy of either. So the
  compile step's first blocker is the SDK kernel include root — a decision
  (vendor that header set, or generate the machine glue from `bsd/machine`),
  recorded rather than guessed at in `Tools/xnuhook/src/compile.rs`, which stays
  empty. The `security/` exports are planned now: `security` joins
  `exporthdrs::DIRS`, and the step copies its seven `PRIVATE_KERNELFILES` under
  `EXPORT_HDRS/security/security/`, so `<security/mac.h>` resolves. `osfmk/mach`
  and `osfmk/machine` joined too: `<mach/mach_types.h>` and `<machine/trap.h>`
  were the compile step's next two holes, and `EXPORT_MI_DIR` lands each at its
  own include name (321 export edges, 414 generate edges in all).
  `osfmk/kern` cannot join yet: its `EXPORT_MI_LIST` runs `patsubst` over
  `$(TIGHTBEAM_MODULES)`, and `exporthdrs`' evaluator refuses what it does not
  model rather than guessing.
  The compile step is written and off: `Tools/xnuhook/src/compile.rs` selects a
  component's `conf/files` entries, builds the `MakeInc.def` include order plus
  the two measured roots (`-I<out>` for mig's `<mach/task.h>`, `-I<src>/bsd` for
  `<machine/types.h>`) and the `DEFINES`/arch lists, but `COMPONENTS` is empty.
  Measured with those flags on `libkern`'s 31 `standard` sources: the arm64
  board defines (`boards::defines`, `makedefs/MakeInc.def:95`) removed the
  `osfmk/arm64/proc_reg.h:255` stop, and 3 sources still fail: `osfmk/os/log.c`
  on a pruned private firehose header, `libkern/coreanalytics/coreanalytics_shim.cpp`
  wanting `DriverKit/OSObject.h` (not in the tree), and the `libkern/gen` C++
  files on `ipc_entry_t` (`osfmk/ipc/ipc_types.h:57`, behind
  `#if defined(MACH_KERNEL_PRIVATE)`, which only osfmk's template sets). A compile edge that fails turns the whole-tree
  build's documented `E-NOT-BUILT` exit 3 into exit 1, so the list stays empty
  until a component builds.
  Re-measured 2026-12-06; `mig` is resolved from `PATH` by forge, not from
  `STAGE1_MIG`.
- GAP-08: an `aarch64-unknown-linux-musl` build of forge, and the musl build of forge in
  `stage1-llvm.yml`, which runs the gnu build in the stage0 target.
- Every workflow uses `actions/checkout@v4` and `actions/cache/restore@v4`, and
  `stage1-llvm.yml:69` and `stage1-buildtools.yml:88` use `actions/cache@v4`; all
  three target Node.js 20. The runner warns "Node.js 20 is deprecated" and forces them
  onto Node.js 24 (the gates and smokes jobs of
  CI run 46330253714).
  Bump them to their Node.js 24 releases.

### Exit criteria

| Criterion (SYSTEM-DESIGN section 6, ROADMAP section 3) | State |
|---|---|
| W0: the tree holds only the section 3.2 layout (WP0.0) | closed (GAP-60): `git ls-tree -d --name-only ad335f6fc7` lists `.cargo .github Boot Docs Foundation Kernel Tests Tools`, and no pre-layout directory is tracked (`git ls-files Kernel/build Kernel/port Kernel/kext_tools Kernel/IOKitUser Apps \| wc -l` prints `0`) |
| W0: `forge` builds the tree with no duplicate names | closed (BUG-27; the `duplicate-name` case fails with `E-DUP-NAME`; `forge negative tests: 14 passed, 0 failed`, CI run 46330253714) |
| W0: `forge` produces Mach-O for x86_64 and arm64 with the ADR-03 triples (WP0.2) | closed (GAP-01; `forge build` asserts the S02 Mach-O contract after every link, `Tools/forge/src/macho.rs`; CI run 46330253714 prints `mach-o ok: hello/hello (MH_EXECUTE, X86_64)` and `(MH_EXECUTE, ARM64)`) |
| W0: manifest schema; `Tests/forge/` schema tests pass (WP0.1) | closed: the negative schema cases pass (`duplicate-name` `E-DUP-NAME`, `name-traversal` `E-SCHEMA`, `unknown-key` `E-UNKNOWN-KEY`, `missing-license` `E-SCHEMA`, within `forge negative tests: 14 passed, 0 failed`) and forge's unit tests pass (`test result: ok. 138 passed; 0 failed`), both in CI run 46330253714, and since `wp/forge-positive` the positive fixture `Tests/forge/positive-schema` runs under `forge test` (`ok   positive-schema`, `test: 10 passed, 0 failed, 0 skipped`, where it was skipped before); the gates at `a708108834`, in the gates image against stage-1 LLVM `76b9aace…`, print `all gates passed`, exit 0 (merge `34ea9f80bd`), and `darwin-clean`'s CI at `438d9aed45` prints the same (CI run 46390626161) |
| W0: `libhello.dylib` is `MH_DYLIB` on both arches (S01 done-when 3) | closed (asserted inside `forge build`; CI run 46330253714 prints `mach-o ok: libhello/libhello.dylib (MH_DYLIB, X86_64)` and `(MH_DYLIB, ARM64)`) |
| W0: compile rules and outputs; a header edit rebuilds only its dependents and a two-dylib test links (WP0.3) | closed: `Tests/forge/same-layer-acyclic` links the `libbase` and `libuser` dylibs on both arches, each passing the `MH_DYLIB` assertion, and `Tests/forge/header-edit` touches `base.h` and requires ninja to rebuild exactly its two includers and the two dylib links (`ok   same-layer-acyclic`, `ok   header-edit`); the gates at `a708108834`, in the gates image against stage-1 LLVM `76b9aace…`, print `all gates passed`, exit 0 (merge `34ea9f80bd`), and `darwin-clean`'s CI at `438d9aed45` prints the same (CI run 46390626161) |
| W0: the header-edit and upward-link tests pass (S01 done-when 4) | closed for W0 by ADR-38: `header-edit` is closed (WP0.3 row); the `upward-link` half moved to W1 (WP1.4a, GAP-66), because the stage-1 `ld64.lld` drops `-upward_library`; until Apple `ld64` links it, forge refuses the link with `E-NOT-BUILT S02`, which the test asserts (`ok   upward-link`), and the test fails once an `ld64` is on `PATH` |
| W0: stage-1 toolchain builds and `--verify` reproduces it; CI uses the cached stage 1 (WP0.4) | closed for the build, the reproduction and CI: LLVM with libclang and `llvm-readtapi` rebuilt and printed `stage1 verify OK: 76b9aace…` (CI run 46303103684); the build tools rebuilt and printed `buildtools verify: rebuild matches the recorded hashes` and `buildtools OK: 5c71ce44…` (CI run 46330253707); the gates job prints `InstalledDir: /src/build/toolchain/76b9aace…/bin` and the smokes job puts the same stage-1 `bin` first on PATH through `Tools/ci/stage1-llvm-bin.sh` (CI run 46330253714); the weekly verify is scheduled on `darwin-clean` as the default branch, and its first run, started by hand, printed `stage1 verify OK: 76b9aace…` (run 46511899381, GAP-64 closed) |
| W0: every merged component scores at least 8/10 in review | closed: all six areas were re-scored at `73cf101e40` by an independent reviewer agent that did not write them, and every area is at 8/10 or better with no criterion at 0 — `Tools/forge` 9, Boot/loader 8, `Tools/mig` 8, `Tools/xnuhook` 8, CI and gates 8, stage-1 bootstrap 9 (reports under `.scratch/review-w0/` and `.scratch/rescore/`); the two blockers the reviews named are fixed, `Tools/xnuhook` creating each plan output's directory (`73cf101e40`) and the crate-licence gate finding a writable Cargo home (`0410ea5a24`) |
| W0: negative tests fail as designed in CI | closed (the negative-test part of GAP-65): `Tests/forge/negative/run.sh`, which `forge test forge-negative` runs since `wp/forge-w0-close` (`Tests/forge/negative/test.toml`), runs every S01 case, `duplicate-name`, `name-traversal`, `unknown-key`, `missing-license`, `layer-violation`, `--forbid`, `same-layer-cycle`, `not-built`, `missing-spdx`, `gpl-header`, `host-header-leak`, `undeclared-include`, `elf-output` and `hook-nondeterministic`, and prints `forge negative tests: 14 passed, 0 failed` (CI run 46330253714) |
| W0: audit and host-tool gate cover the tree (WP0.5) | closed (GAP-09, GAP-10, GAP-56): CI run 46330253714 prints `host tool gate OK: 48 files scanned, no GPL program is invoked by the build`, `crate licence gate OK: 52 crates`, `vendored licence gate OK: 2 trees, 5 files`, `planted gate tests: 60 passed, 0 failed` and runs `forge audit license` under `set -euo pipefail` |
| W0: no GPL material in the repository (WP0.6) | closed (GAP-46: migcom's bison/flex output and XNU's Bison outputs pruned and enforced by `VENDORS.prune`; `Tools/xnuhook` plans the XNU parsers' byacc regeneration; CI run 46330253714 prints `vendors gate OK: 2 vendored trees match their pins; 5 _PROVENANCE files match VENDORS`) |
| W0: `VENDORS` at the root (WP0.7) | closed (GAP-14, GAP-31; `vendors gate OK: 2 vendored trees match their pins; 5 _PROVENANCE files match VENDORS`, CI run 46330253714) |
| W0: correct `_PROVENANCE` everywhere | closed (GAP-31, GAP-58; ADR-37: every `VENDORS` entry names its `_PROVENANCE` file and `forge vendors check` holds it to the entry, `vendors gate OK: 2 vendored trees match their pins; 5 _PROVENANCE files match VENDORS` from `Tools/ci/gates.sh` in the gates image at `e19188c53a`, exit 0; the same lines in `darwin-clean`'s CI at `ad335f6fc7`, CI run 46330253714, gates job) |
| W0: SPDX on every file we own | closed (GAP-45, GAP-57; ADR-37: every tracked file outside `VENDORS` trees, the ten exempt files waiving only the header; owner decision open on CC-BY-4.0 for the Code of Conduct; `SPDX gate: OK` and `planted gate tests: 60 passed, 0 failed` from `Tools/ci/gates.sh` in the gates image at `e19188c53a`, exit 0; the same lines in `darwin-clean`'s CI at `ad335f6fc7`, CI run 46330253714, gates job) |
| W0: every section 5.6 gate runs in CI (WP0.8) | closed (GAP-33, GAP-40): inside the pinned image CI run 46330253714 runs `cargo test` and clippy, `forge build` for both arches with the Mach-O assertion, the licence audit and host-tool gate, the format gate, the negative tests, the mig golden comparison (`mig golden test OK`), `forge test byacc-grammars`, the vendored-tree check and the four boot smokes; no tier is reached yet, so the tier harness has nothing to run |
| W0: the Mach-O test kernel boots in QEMU on x86_64 (WP0.9) | closed (BUG-01, BUG-04 and BUG-13 closed, BUG-02 closed for x86_64, BUG-03 closed for W0 with its IDT window open for W1; CI run 46330253714, job "boot smokes in the pinned image", prints `smoke-macho: high-half LC_UNIXTHREAD kernel booted`) |
| W0: one probe runs on a Mac and its spec is merged (WP0.10) | closed: all seven probes ran on a Mac15,6 (M3 Pro, macOS 26.3, 25D125), results in `Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt` and `Tests/probes/results/20261130T085437Z-Mac15,6-25D125-workdir.txt` (HFS+), and the seven `Docs/spec/syscall/` specs cite them; every arm64 claim is settled; the x86_64 claims of `trap.md` and `mmap.md` stay `pending-probe` until a `translated=0` run on an Intel Mac |
| W0: GRUB rig and `Kernel/build/` removed | closed (GAP-17; `git ls-files Kernel/build \| wc -l` prints `0`) |
| W1: kernel links with no stubs, both arches | open (GAP-12–GAP-16): `exporthdrs::DIRS` lays out `osfmk/kern`, `san/memory`, `san/coverage` and `bsd/skywalk` with its six `INSTINC_SUBDIRS` (one flat `EXPORT_HDRS/bsd/skywalk/`); mig plans XNU's `_user.c`/`_server.c` names, writes server headers with `-sheader` and lays the SDK's `<System/mach/…>` imports out beside them; forge's Mach-O flags carry `-fblocks`; doconf writes `CONFIG_DEFINES` and leaves out `CONFIG_CPU_COUNTERS` (VMAPPLE defines no `CPMU_PMC_COUNT`); `syscalls::generate` (GAP-41's kernel side) runs `bsd/kern/makesyscalls.sh` over the unifdef'd `bsd/kern/syscalls.master` and exports `sysproto.h`/`syscall.h`. Measured: libkern 27/31, bsd 132/148, osfmk 199/214, security 1/1 (359/394). `compile::sources` never plans `osfmk/corecrypto` — those files carry Apple's Internal Use License Agreement, so ADR-12 has BoringSSL's `libcc_kext` stand in for them, not their own compile. Frontier: 9 at `ipc_entry_bits_t` (the kernel's user-type switch), 7 at the `_ut`/`vm_addr_struct_t` signatures. Measured again 2026-12-14 by running the plan directly after the `ipc-space-lock-types` include patch, 180 of 1024 units failing on x86_64 and 185 on arm64 (was 197/195), with the causes counted under GAP-15 |
| W1: loader boots XNU to its banner, both arches | open (BUG-02 for arm64, BUG-03 (closed for W0; IDT window open, W1), BUG-06, GAP-39, the kernel link) |
| W1: T0 passes on both arches | open (GAP-07) |
| W1: P2, P9, P10 recorded | open |

## The macOS 26.5 components (wave 1)

Every Apple open-source component the macOS 26 release publishes and GRAPHYX needs is
imported at the tag `apple-oss-distributions/distribution-macOS` names for it at release
tag `macos-265` (`macOS 26.5`), whole, as its component's folder (ADR-57, ADR-71);
`Tools/fetch/distribution-tags.sh` compares every pin with that manifest and passed for
all 24 Apple trees on 2026-12-13. Files are tracked paths (`git ls-files`); "builds" is
no everywhere: no tree here links anything yet. The one exception is not a link: xnu's
user headers are staged by `xnu-headers` ("Userland core" at the end of this file).

| component | layer | tag | files | builds | wave |
|---|---|---|---|---|---|
| Kernel/xnu | kernel | xnu-12377.121.6 | 6023 | no | 0 |
| Frameworks/IOKitUser | frameworks | IOKitUser-100231.120.3 | 337 | no | 1 |
| Commands/kext_tools | commands | kext_tools-779 | 148 | no | 1 |
| Libraries/libSystem | foundation | Libsystem-1356 | 24 | no | 1 |
| Libraries/Libc | foundation | Libc-1752.120.2 | 1500 | no | 1 |
| Libraries/libplatform | foundation | libplatform-375.120.2 | 137 | no | 1 |
| Libraries/libpthread | foundation | libpthread-539.100.4 | 208 | no | 1 |
| Libraries/libmalloc | foundation | libmalloc-812.100.31 | 220 | no | 1 |
| Libraries/libclosure | foundation | libclosure-96 | 139 | no | 1 |
| Libraries/compiler-rt | foundation | llvmorg-21.1.6 (compiler-rt/lib/builtins) | 435 | builds for both targets as `libcompiler_rt.dylib` (ADR-105), `forge test compiler-rt` | 1 (imported 2026-12-17) |
| Libraries/AvailabilityVersions | foundation | AvailabilityVersions-157.2 | 19 | headers generated and staged; table extended to macOS 26.5 by 3 patches (ADR-94) | 1 (imported 2026-12-17, ADR-91) |
| Libraries/CarbonHeaders | foundation | CarbonHeaders-18.1 | 12 | MacTypes.h and 3 more staged (ADR-96) | 1 (imported 2026-12-17) |
| Libraries/libdispatch | foundation | libdispatch-1542.100.32 | 234 | headers staged (ADR-96); library built as `libdispatch.dylib` from its C members (ADR-124, ADR-125), `forge test libdispatch` | 1 (imported 2026-12-17) |
| Kernel/Extensions/IOUSBFamily | kernel | IOUSBFamily-560.4.2 | 331 | IOKit.framework usb headers staged; kext not built (ADR-96) | 1 (imported 2026-12-17) |
| Kernel/Extensions/IOHIDFamily | kernel | IOHIDFamily-2238.120.5 | 173 | builds into IOHIDFamily.kext: `smoke-input.sh` types on a virtual keyboard and moves a virtual mouse; no USB device yet (ADR-622 to 626) | 1 (imported 2026-12-31) |
| Kernel/Extensions/IOHIDEventHeaders | kernel | IOHIDFamily-1915.140.3 | 4 | builds into IOHIDFamily.kext: `smoke-input.sh` types on a virtual keyboard and moves a virtual mouse; no USB device yet (ADR-622 to 626) | 1 (imported 2026-12-31) |
| Kernel/Extensions/IOFireWireFamily | kernel | IOFireWireFamily-492 | 189 | IOKit.framework firewire headers staged; kext not built (ADR-96) | 1 (imported 2026-12-17) |
| Libraries/dyld | foundation | dyld-1378 | 485 | headers staged; built as `/usr/lib/dyld` (ARM64, X86_64 `MH_DYLINKER`) by `forge build` (ADR-133, ADR-134) | 1 |
| Libraries/libcxx | foundation | llvmorg-21.1.6 | 1933 | headers staged as `libcxx-headers`; `/usr/lib/libc++.1.dylib` with LLVM's ABI list of exports for both targets (ADR-196); dyld and libdyld keep the static archive (ADR-132) | 2 (vendored 2026-12-22, ADR-132) |
| Libraries/libcxxabi | foundation | llvmorg-21.1.6 | 41 | `/usr/lib/libc++abi.dylib` for both targets (ADR-196); dyld and libdyld keep the static archive (ADR-132) | 2 (vendored 2026-12-22, ADR-132) |
| Libraries/objc4 | foundation | objc4-951.7 | 417 | no | 0 (re-pinned, wave 1) |
| Frameworks/Security | frameworks | Security-61901.120.67 | 15435 | in part: certificates, six policies and random bytes for both targets, with thirteen patches; headers from `Security-headers`; run on a booted system against macOS (`Docs/spec/Security.md`, S2) | 1 |
| Libraries/libDER | foundation | Security-58286.41.2, one directory | 17 | `libDER.a` for both targets with seven patches (ADR-521, ADR-690), headers from xnu; `forge test libDER` | 1 |
| Services/configd | server | configd-1405.120.5 | 412 | no | 1 |
| Services/Libnotify | server | Libnotify-348.120.4 | 102 | no | 1 |
| Services/mDNSResponder | server | mDNSResponder-2881.120.11 | 550 | no | 1 |
| Commands/shell_cmds | commands | shell_cmds-329 | 977 | no | 1 |
| Commands/file_cmds | commands | file_cmds-479 | 234 | no | 1 |
| Commands/text_cmds | commands | text_cmds-199 | 1150 | no | 1 |
| Commands/system_cmds | commands | system_cmds-1042.120.1 | 280 | no | 1 |
| Commands/network_cmds | commands | network_cmds-741.100.2 | 102 | no | 1 |
| Commands/adv_cmds | commands | adv_cmds-237 | 160 | no | 1 |
| Commands/misc_cmds | commands | misc_cmds-45 | 89 | no | 1 |
| Commands/diskdev_cmds | commands | diskdev_cmds-757 | 126 | no | 1 |

The import tasks that resolve to something already in the tree or to nothing the
release publishes:

| asked for | where it landed |
|---|---|
| libsyscall | inside `Kernel/xnu/libsyscall` — xnu publishes it, no separate project |
| xnu's libkern | inside `Kernel/xnu/libkern` — same |
| CF | `Frameworks/CoreFoundation`, swift-corelibs-foundation 6.4.4 (ADR-174); the 26.5 manifest names no CF tag, so ADR-57's comparator reports it outside the release |
| libdispatch | not imported. `Tools/toolchain/libdispatch` at `swift-6.4.3-RELEASE` (Apache-2.0, swift-corelibs-libdispatch, wave 0) is the host build for ld64. Corrected 2026-12-17: this row said the 26.5 manifest names no `libdispatch` tag; it names `libdispatch-1542.100.32`, which libSystem will need |
| Libm | not published for 26.5: the manifest at `macos-265` names no `Libm` project (171 projects; `libm` matches only `libmalloc` and `libmd`), although `apple-oss-distributions/Libm` still publishes `Libm-2026`. ADR-57 makes that manifest the pin of record, so there is no 26.5 tag to pin, no `Libraries/libm` was created and no row above names one; the math symbols libSystem must supply stay on the fallback SYSTEM-DESIGN S13 already records (FreeBSD `msun`, BSD-2-Clause, clean-room) |
| launchd | not published: `apple-oss-distributions/launchd` is stale at `launchd-842.92.1` (10.8-era) and the 26.5 manifest names none, so nothing was imported; `Services/` stays as DESIGN 3.2 lists it |
| SystemConfiguration | no repository exists under that name in `apple-oss-distributions`; the 26.5 manifest publishes `configd`, which is imported as `Services/configd`, and `system_config`, which the task list does not name and which is not imported |
| cctools/ld64 | `Tools/toolchain/ld64` and the `llvm-project` pin (wave 0) cover the toolchain; the 26.5 manifest names neither, so ADR-57 reports them outside the release |

## Userland core (dyld, libSystem, objc4)

The goal is `libSystem.B.dylib`, `dyld` and `libobjc.A.dylib` built from the trees above
for x86_64 and arm64, without a kernel that boots. The work goes in dependency order;
this table is where it stands. A row says "builds" only for what `forge build` produced on
the date given, and each claim below the table quotes the command and its exit status.

| step | component | state (2026-12-17) |
|---|---|---|
| 1 | `xnu-headers`: the kernel's user headers | builds for both targets; the staged trees equal xnu's own `make installhdrs` |
| 1 | `forge syscalls`: `sys/syscall.h` and the system call stubs | written; output compared with Apple's two scripts |
| 2 | `AvailabilityVersions`, `TargetConditionals`: the SDK's own headers | build for both targets (ADR-91) |
| 2 | the headers of libpthread, libplatform, libmalloc, libclosure, Libc, dyld, objc4 | staged for both targets; a C file that includes 34 of them compiles |
| 2 | `libsyscall-headers`: `mach/mach.h`, the mig interfaces, `spawn.h`, `libproc.h`, … | builds for both targets; `<unistd.h>`, `<mach/mach.h>` and `<malloc/malloc.h>` now compile |
| 2 | `libsyscall` → `libsystem_kernel.dylib` | working: builds for both targets (`forge build -t x86_64-graphyx libsyscall`, `forge build -t arm64-graphyx libsyscall`, ADR-96) from 170 sources (`Manifests/libsyscall/sources.md`); no `-undefined dynamic_lookup`; `forge check-links` passes on both targets with no gaps; 1564/1566 exports match `Docs/spec/libsystem_kernel-exports.md`; `forge test libsystem_kernel` 14 checks |
| 2 | `libplatform` → `libsystem_platform.dylib` | builds for both targets from every published source for x86_64 and arm64 (51/48 files; ADR-107, omitted sources in ADR-108): locks, semaphores, once, init, setjmp/longjmp, ucontext, cache control, atomics, timingsafe and the string set with `VARIANT_STATIC` public wrappers (ADR-106, ADR-109); 225/219 exports match `Docs/spec/libsystem_platform-exports.md`; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets (38/39 undefined, all in libsyscall); `forge test libplatform` 12 checks |
| 2 | `libpthread` → `libsystem_pthread.dylib` | builds for both targets (ADR-101, ADR-102) from 13 sources (`Manifests/libpthread/sources.md`); no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 207/207 exports match `Docs/spec/libsystem_pthread-exports.md`; `forge test libpthread` 10 checks |
| 2 | `libmalloc` → `libsystem_malloc.dylib` | builds for both targets from 31 C sources plus the DTrace provider header (`Manifests/libmalloc/sources.md`), linked to libcorecrypto's SHA-256 (ADR-103); no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 118/118 exports match `Docs/spec/libsystem_malloc-exports.md`; `forge test libmalloc` 10 checks |
| 2 | `libclosure` → `libsystem_blocks.dylib` | builds for both targets from 3 sources, with the Objective-C classes of blocks (ADR-270), two patches (`Manifests/libclosure/sources.md`; ADR-104); links libsystem_platform, libsystem_malloc and libcompiler_rt, and libobjc upward; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 37/37 exports match `Docs/spec/libsystem_blocks-exports.md`; `forge test libclosure` 12 checks |
| 2 | `compiler-rt` → `libcompiler_rt.dylib` | builds for both targets from the pinned LLVM 21.1.6 builtins (`Manifests/compiler-rt/sources.md`; ADR-105); links libpthread, libsyscall and libmalloc; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 159/146 exports match `Docs/spec/libcompiler_rt-exports.md`; `forge test compiler-rt` 12 checks |
| 2 | `libunwind` → `libunwind.dylib` | builds for both targets from the pinned LLVM 21.1.6 libunwind subtree (`Manifests/libunwind/sources.md`; ADR-153), 8 sources, native-only; links libsystem_platform and libsystem_malloc; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 42/42 exports match `Docs/spec/libunwind-exports.md` (Apple's name record has 43; the private extension is listed as Gap); `forge test libunwind` 10 checks |
| 2 | Libc → `libsystem_c.dylib` | builds for both targets from 564 sources plus `x86_64/gen/mcount.s` and 31 variant sources (`Manifests/Libc/sources.md`; ADR-119), `libc-features.h` generated by `forge libc-features` (no Perl); links libsystem_kernel, libsystem_platform, libsystem_pthread, libsystem_malloc, libsystem_blocks, libcorecrypto and libsystem_m; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 1348/1309 exports match `Docs/spec/libsystem_c-exports.md` (22 libsystem_platform re-exports and `__atexit_receipt` listed as gaps); `forge test libsystem_c` 12 checks |
| 2 | `libsystem_m` → `libsystem_m.dylib` | working: builds for both targets from FreeBSD msun `release/14.5.0` (`Libraries/msun`, pinned) and the clean-room Darwin layer `Libraries/libsystem_m` (`Manifests/libsystem_m/sources.md`; ADR-121, ADR-122): 252 C sources on x86_64, 197 on arm64; links only `libsystem_platform.dylib` (`_memset`/`_bzero`); no `-undefined dynamic_lookup`; `forge check-links` passes on both targets with no gaps; 397/376 exports match `Docs/spec/libsystem_m-exports.md` (Apple's SIMD vector, matrix, `_Float16` and `$fenv_access_off` families listed as Gap, ADR-121); `forge test libsystem_m` 12 checks |
| 2 | `libdispatch` → `libdispatch.dylib` | working: builds for both targets from apple-oss-distributions/libdispatch `1542.100.32` (`Libraries/libdispatch`, pinned; `Manifests/libdispatch/sources.md`; ADR-124, ADR-125, ADR-270), 24 C sources, `block.cpp`, the three Objective-C sources and 5 mig-generated C files; its objects are Objective-C objects; links libobjc upward and 8 siblings (`libsystem_platform`, `libsystem_pthread`, `libsystem_malloc`, `libsystem_c`, `libsystem_kernel`, `libsystem_blocks`, `libcompiler_rt`, `libdyld`); no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 755/757 exports match `Docs/spec/libdispatch-exports.md`; `forge test libdispatch` 12 checks |
| 2 | `libxpc` → `libxpc.dylib` | working (clean-room subset): builds for both targets from `Libraries/libxpc` (BSD-2-Clause, `Manifests/libxpc/sources.md`; ADR-158, spec `Docs/spec/libxpc.md`), 6 C sources; links 8 siblings (`libsystem_platform`, `libsystem_pthread`, `libsystem_malloc`, `libsystem_c`, `libsystem_kernel`, `libsystem_blocks`, `libdispatch`, `libcompiler_rt`); no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 143/143 exports match `Docs/spec/libxpc-exports.md` (Apple's name record has 798; the rest are listed there by family, ADR-158); Mach services, pipes, property lists and the bootstrap calls are in (ADR-184), and launchd, their other end, is `Services/launchd` (ADR-250, `Docs/spec/launchd.md`); `forge test libxpc` 12 checks; `Tests/host/libxpc_behaviour` runs connections against a model of Mach ports, 27 cases under ASan/UBSan and TSan, `Tests/host/libxpc_plist` checks the property list reader, and `Tests/boot/smoke-machipc.sh` checks that model on the booted kernel (ADR-164); not yet run as a dylib on GRAPHYX |
| 2 | `libsystem_notify` → `libsystem_notify.dylib` | working (client; no notifyd): builds for both targets from the pinned `Services/Libnotify` (`Libnotify-348.120.4`, APSL-2.0, `Manifests/libsystem_notify/sources.md`; one patch, ADR-138), 3 C sources plus `notify_ipc.defs` and `notify_old_ipc.defs`; probe header staged as no-ops; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 23/23 exports match `Docs/spec/libsystem_notify-exports.md`; `forge test libsystem_notify` 10 checks |
| 2 | `libsystem_trace` → `libsystem_trace.dylib` | working (clean-room log objects and send shims; no logd): builds for both targets from `Libraries/libsystem_trace/src` (`Docs/spec/os-log.md`, `Docs/spec/os-signpost.md`, `Docs/spec/libsystem_trace.md`; ADR-139, ADR-557); headers staged by `libsystem_trace-headers` so libsyscall, libpthread, libmalloc and Libc compile without a cycle; links libsystem_platform, libsystem_pthread, libsystem_malloc, libsystem_c, libsystem_kernel and libcompiler_rt; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets with no gaps; 15/15 exports match `Docs/spec/libsystem_trace-exports.md`; `forge test libsystem_trace` 11 checks |
| 2 | `libsystem_info` → `libsystem_info.dylib` | working (import; 3 private modules off): builds for both targets from the pinned `Libinfo-600` tree (`Libraries/libsystem_info`, APSL-2.0; `Manifests/libsystem_info/sources.md`; ADR-140); 4 local patches (private platform headers, configuration_profile includes, private mDNS failover attribute dropped, NIS type names aligned); clean-room `arpa/nameser.h`, `xpc/private.h` and `rpcsvc/yp*.h`/`yppasswd.h` staged; links libsystem_platform, libsystem_pthread, libsystem_malloc, libsystem_c, libsystem_kernel, libsystem_notify, libsystem_trace, libxpc, libdispatch, libsystem_blocks and libcompiler_rt; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 422/422 exports on both targets (`Docs/spec/libsystem_info-exports.md`); `forge test libsystem_info` 10 checks |
| 2 | `libsystem_asl` → `libsystem_asl.dylib` | working (client; no aslmanager): builds for both targets from the pinned `syslog-406` tree (`Libraries/libsystem_asl`, APSL-2.0; `Manifests/libsystem_asl/sources.md`; ADR-141), 2 local patches (os_activity dropped, match list return), clean-room `xpc/private.h` and Libc headers staged; links libsystem_platform, libsystem_pthread, libsystem_malloc, libsystem_c, libsystem_kernel, libsystem_notify, libsystem_trace, libsystem_info, libxpc, libdispatch, libsystem_blocks and libcompiler_rt; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets; 256/256 exports match `Docs/spec/libsystem_asl-exports.md`; `forge test libsystem_asl` 10 checks |
| 2 | `libsystem_collections` → `libsystem_collections.dylib` | working: builds for both targets from the pinned Libc collections (`Libraries/Libc/collections`, APSL-2.0; `Manifests/libsystem_collections/sources.md`; ADR-142), clean-room `os/base_private.h`; links libsystem_platform, libsystem_blocks, libsystem_c, libsystem_kernel, libsystem_pthread, libsystem_malloc and libcompiler_rt; `forge check-links` passes on both targets with no gaps; 57/57 exports match `Docs/spec/libsystem_collections-exports.md`; `forge test libsystem_collections` 10 checks |
| 2 | `libsystem_darwin` → `libsystem_darwin.dylib` | working: builds for both targets from the pinned Libc libdarwin (`Libraries/Libc/libdarwin`, APSL-2.0; `Manifests/libsystem_darwin/sources.md`; ADR-143), 12 sources and our `system_version.c` (ADR-557), Libc patch `0008` (APFS dirstat include dropped), clean-room headers; links libplatform, libclosure, Libc, libsyscall, libpthread, libmalloc, libdispatch, libxpc, libunwind, libsystem_trace and libcompiler_rt; `forge check-links` passes on both targets; 76/76 exports match `Docs/spec/libsystem_darwin-exports.md`; `forge test libsystem_darwin` 11 checks |
| 2 | `libcopyfile` → `libcopyfile.dylib` | working: builds for both targets from the pinned copyfile-240 tree (`Libraries/libcopyfile`, APSL-2.0; `Manifests/libcopyfile/sources.md`; ADR-144), 2 sources, patch `0001` selects the source's no-quarantine fallback, clean-room `Kernel/sys/decmpfs.h`, staged xnu `fsctl.h`/`content_protection.h` with `-DPRIVATE`; links libplatform, libclosure, Libc, libsyscall, libpthread, libmalloc, libdispatch, libxpc, libsystem_info, libsystem_asl and libcompiler_rt; `forge check-links` passes on both targets; 11/11 exports match `Docs/spec/libcopyfile-exports.md`; `forge test libcopyfile` 10 checks |
| 2 | `libsystem_configuration` → `libsystem_configuration.dylib` | working (client; export subset): builds for both targets from the pinned configd-1405.120.5 tree (`Services/configd`, APSL-2.0; `Manifests/libsystem_configuration/sources.md`; ADR-145), 1 source (`libSystemConfiguration_client.c`), empty clean-room `vproc.h`/`vproc_priv.h`; links libxpc, libdispatch, libsystem_trace, Libc, libsyscall, libpthread, libmalloc, libclosure and libcompiler_rt; `forge check-links` passes on both targets; 3/36 exports on both targets (`Docs/spec/libsystem_configuration-exports.md`), the rest absent from the tag or `__private_extern__`; `forge test libsystem_configuration` 10 checks |
| 2 | `libsystem_dnssd` → `libsystem_dnssd.dylib` | working: builds for both targets from the pinned mDNSResponder-2881.120.11 tree (`Services/mDNSResponder/mDNSShared`, Apache-2.0; `Manifests/libsystem_dnssd/sources.md`; ADR-147), 4 sources, `-DMDNS_NO_STRICT=1`; links Libc, libsyscall, libpthread, libmalloc, libdispatch, libsystem_trace, libsystem_asl, libplatform, libclosure and libcompiler_rt; `forge check-links` passes on both targets, no gaps; 76 exports match `Docs/spec/libsystem_dnssd-exports.md` (61 API/SPI + 15 internal TLV helpers); `forge test libsystem_dnssd` 10 checks; needs a running mDNSResponder |
| 2 | `libcommonCrypto` → `libcommonCrypto.dylib` | working, 25 names missing: builds for both targets from the pinned `Libraries/libcommonCrypto` (`CommonCrypto-600035`, APSL-2.0; ADR-146) on `Kernel/libcc_kext` (ADR-340, ADR-341, ADR-350 to ADR-356), all its published sources but `CommonCollabKeyGen.c`, with twelve patches (`Manifests/libcommonCrypto/patches`); libSystem reexports it; 220/245 exports match `Docs/spec/libcommonCrypto-exports.md`, `forge test libcommonCrypto_dylib` 13 checks. On the host: Apple's CCRegression programs and our own, with a fuzzer (`Tests/host/libcommonCrypto`), every cipher and mode against published vectors and two other implementations (`Tests/host/libcc_kext_symmetric`), EC, RSA and DH against OpenSSL both ways. On GRAPHYX: `/bin/commoncrypto` of the `userland` image uses every family of the interface. Missing: `CCCKG*`, which no public text defines, and `CCECCryptorTwinDiversify*` (`Docs/spec/commoncrypto.md`) |
| 2 | `libmacho` → `libmacho.dylib` | working (clean-room subset): BSD-2-Clause code in `Libraries/libmacho` (`src/arch.c`, `src/swap.c`, `src/sect.c`; `Manifests/libmacho/sources.md`; ADR-148), headers from `Manifests/libmacho-headers` and staged `mach-o/getsect.h`/`mach-o/reloc.h`; links Libc for `_NSGetMachExecuteHeader`; `forge check-links` passes on both targets, no gaps; 72/90 exports match `Docs/spec/libmacho-exports.md` (21 arch/section + 51 `swap_*`; 18 names not declared in open-source headers, listed in ADR-148); `forge test libmacho` 10 checks |
| 2 | `libcache` → `libcache.dylib` | working (clean-room subset): builds for both targets from `Libraries/libcache` (`Docs/spec/libcache.md`, ADR-151), written from the public manual pages; links Libc, libsyscall, libpthread, libmalloc and libplatform; `forge check-links` passes on both targets with no gaps; 14 exports match `Docs/spec/libcache-exports.md` (20 names open); `forge test libcache` 11 checks |
| 2 | `libsystem_coreservices` → `libsystem_coreservices.dylib` | working (clean-room subset): builds for both targets from `Libraries/libsystem_coreservices` (`Docs/spec/libsystem_coreservices.md`, ADR-150); header `<dirhelper_priv.h>` in `Manifests/libsystem_coreservices-headers`, declared by Libc's `confstr.c`; links Libc, libsyscall and libmalloc; `forge check-links` passes on both targets with no gaps; 3 exports match `Docs/spec/libsystem_coreservices-exports.md` (15 names open); `forge test libsystem_coreservices` 11 checks |
| 2 | `libsystem_sandbox` → `libsystem_sandbox.dylib` | working (clean-room subset; no kernel policy): builds for both targets from `Libraries/libsystem_sandbox` (`Docs/spec/libsystem_sandbox.md`, ADR-149), `sandbox_init*` fail with `ENOTSUP`, queries return 0; links Libc, libsyscall and libmalloc; `forge check-links` passes on both targets with no gaps; 6 exports match `Docs/spec/libsystem_sandbox-exports.md` (160 names open); `forge test libsystem_sandbox` 11 checks |
| 2 | `libkeymgr` → `libkeymgr.dylib` | experimental (2026-12-22): GRAPHYX's own clean-room keymgr (`Libraries/libkeymgr`, 2 C sources, `Manifests/libkeymgr/sources.md`; spec `Docs/spec/keymgr.md`; ADR-136), no Apple or GCC source used; links 5 siblings (`libsystem_kernel`, `libsystem_platform`, `libsystem_pthread`, `libsystem_malloc`, `libsystem_c`); no `-undefined dynamic_lookup`; no entry in `Manifests/known-gaps.toml`; 5/5 exports recorded in `Docs/spec/libkeymgr-exports.md`, with `_keymgr_get_and_lock_processwide_ptr_2`, `__keymgr_dwarf2_register_sections`, `__keymgr_initializer` and `__keymgr_global` listed as Gap and not stubbed; `forge test libkeymgr` 10 checks and `forge test libkeymgr_behaviour` 58 check lines (a second time under ThreadSanitizer in the host matrix). Built and tested in the gates, not on the author's Mac, which has no stage-1 toolchain. Every claim about macOS 26 waits for probe `keymgr/api` (request R8) to run on a Mac; the row stays `experimental` until its results are in `Tests/probes/results/` |
| 2 | `libSystem.B.dylib` umbrella | experimental (partial member set): builds for both targets from the pinned `Libraries/libSystem` (`init.c`, `CompatibilityHacks.c`; one patch, `Manifests/libSystem/patches`; ADR-157, ADR-159); forge reads `requiredlibs`/`optionallibs` itself and re-exports the 29 built members (`libcache`, `libcommonCrypto`, `libcompiler_rt`, `libcopyfile`, `libcorecrypto`, `libdispatch`, `libdyld`, `libkeymgr`, `libmacho`, `libremovefile`, `libsystem_asl`, `libsystem_blocks`, `libsystem_c`, `libsystem_collections`, `libsystem_configuration`, `libsystem_coreservices`, `libsystem_darwin`, `libsystem_dnssd`, `libsystem_info`, `libsystem_kernel`, `libsystem_m`, `libsystem_malloc`, `libsystem_notify`, `libsystem_platform`, `libsystem_pthread`, `libsystem_sandbox`, `libsystem_trace`, `libunwind`, `libxpc`), skipping unbuilt members; no `-undefined dynamic_lookup`; `forge check-links` passes on both targets (2026-12-22: x86_64 60 undefined, arm64 36 undefined, all exported by those members); installs the `libSystem.dylib`/`libc.dylib` … `libgcc_s.1.dylib` symlinks and the `System.framework` links; `forge test libSystem` (12 checks: identity, re-exports, `check-links`, layout, link probe through `-lSystem`, `System/surface.h` probe) |
| 3 | `dyld` → `/usr/lib/dyld`, `libdyld` → `libdyld.dylib`, `libc++.1.dylib`, `libc++abi.dylib` | working: builds for both targets from pinned `Libraries/dyld` (dyld-1378) with `Libraries/libcxx` and `Libraries/libcxxabi` (ADR-132, ADR-133, ADR-134); `dyld` is `MH_DYLINKER` and `libdyld.dylib` is `MH_DYLIB`, each passing forge's Mach-O check; the lower half (`libplatform`, `libmalloc`, `libpthread`, a curated Libc subset as `libc_dyld`, `libcompiler_rt`, `libc++`, `libc++abi`) is linked static; no `-undefined dynamic_lookup`; whole-tree `forge build -t x86_64-graphyx` and `-t arm64-graphyx` exit 0 (2026-12-22) |
| 4 | `libobjc.A.dylib` | working: Apple's objc4-951.7 for both targets, four patches (`Docs/spec/objc4.md`, ADR-270), in every process; 392/422 exports match `Docs/spec/libobjc-exports.md` (`Tools/ci/objc-exports.sh`); `/bin/objc` of the `userland` image runs 75 checks on GRAPHYX. Apple's own suite runs on both in `Tests/boot/smoke-objc.sh`, and `Tests/conformance/objc4/known-failures.txt` names what cannot pass yet (ADR-271) |
| 4 | CoreFoundation, Foundation | CoreFoundation runs on GRAPHYX for both targets (ADR-198); it is not bridged to Objective-C yet, and Foundation is not built |

### libcommonCrypto owner request: corecrypto API (2026-12-22)

Answered: of the rows below only `ccckg2.h`, which no public text defines, and
`cc_absolute_time.h`, which no Darwin build includes, do not exist
(`Docs/spec/commoncrypto.md`). What follows is the request as it was made.

`Libraries/libcommonCrypto/lib` includes 45 distinct `<corecrypto/...>` headers.
`Manifests/libcorecrypto` (`Kernel/libcc_kext/include/corecrypto`, 86 headers)
provides 35 of them. These 10 are missing, with what CommonCrypto needs from each
and the first use:

| Missing header | Included at | Declarations CommonCrypto needs (file:line) |
|---|---|---|
| `corecrypto/cc_absolute_time.h` | `lib/CommonKeyDerivation.c:77` | `cc_absolute_time()` at `lib/CommonKeyDerivation.c:78` (`#define absolute_time cc_absolute_time`), called `:125`, `:127` |
| `corecrypto/cc_priv.h` | `lib/CommonHMAC.c:32`, `lib/CommonDH.c:30`, `lib/CommonDigest.c:31`, `lib/CommonBigNum.c:33`, `lib/CommonCryptorChaCha20.c:29`, `lib/CommonCryptorChaCha20Poly1305.c:29`, `lib/timingsafe_bcmp.c:31` | `CC_LOAD32_BE` at `lib/CommonBigNum.c:290`; `CCERR_OK` at `lib/CommonCryptor.c:191`, `lib/CommonCryptorGCM.c:63`, `lib/CommonRandom.c:80`, `lib/CommonCryptorChaCha20.c:36`, `lib/CommonCryptorChaCha20Poly1305.c:36`, `lib/CommonCollabKeyGen.c:51`, `lib/CommonECCryptor.c:581`, `lib/CommonRSACryptor.c:150`, `lib/CommonSymmetricKeywrap.c:68`, `lib/corecryptoSymmetricBridge.c:358`; `CCERR_PARAMETER` at `lib/CommonCryptorGCM.c:65`, `lib/CommonCollabKeyGen.c:53`, `lib/CommonCryptorChaCha20.c:38`, `lib/CommonCryptorChaCha20Poly1305.c:38`, `lib/CommonECCryptor.c:539`; `CCERR_INTEGRITY` at `lib/CommonCollabKeyGen.c:55`; `CCERR_CALL_SEQUENCE` at `lib/CommonCollabKeyGen.c:57`; `CCERR_INVALID_SIGNATURE` at `lib/CommonRSACryptor.c:630`; `CCERR_VALID_SIGNATURE` at `lib/CommonRSACryptor.c:641` |
| `corecrypto/ccchacha20poly1305_priv.h` | `lib/CommonCryptorChaCha20.c:31`, `lib/CommonCryptorChaCha20Poly1305.c:31` | `CCCHACHA20_NONCE_NBYTES` at `lib/CommonCryptorChaCha20.c:50`, `lib/CommonCryptorChaCha20Poly1305.c:50`; `ccchacha20()` at `lib/CommonCryptorChaCha20.c:67`; `CCPOLY1305_TAG_NBYTES` at `lib/CommonCryptorChaCha20Poly1305.c:53`; `ccchacha20poly1305_info()` and `ccchacha20poly1305_encrypt_oneshot()` at `lib/CommonCryptorChaCha20Poly1305.c:75`; `ccchacha20poly1305_decrypt_oneshot()` at `lib/CommonCryptorChaCha20Poly1305.c:91` |
| `corecrypto/ccckg2.h` | `lib/CommonCollabKeyGen.c:14` | `ccckg2_ctx_t` at `:27`; `ccckg2_params_p224_sha256_v2()` at `:266`; `ccckg2_params_t` and `ccckg2_sizeof_commitment()` at `:272`; `ccckg2_sizeof_share()` at `:278`; `ccckg2_sizeof_opening()` at `:284`; `ccckg2_sizeof_ctx()` at `:290`; `ccckg2_init()` at `:295`; `ccckg2_ctx_cp()` at `:391`; `ccckg2_contributor_commit()` at `:364`; `ccckg2_owner_generate_share()` at `:377`; `ccckg2_contributor_finish()` at `:398`; `ccckg2_owner_finish()` at `:429` |
| `corecrypto/ccdh_gp.h` | `lib/CommonDH.c:32` | `ccdh_const_gp_t` at `lib/CommonDH.c:42`; `ccdh_gp_rfc3526group05()` at `:50`; `ccdh_gp_prime_bitlen()` at `:108` |
| `corecrypto/ccec_priv.h` | `lib/CommonECCryptor.c:32` | `ccec_keysize_is_supported()` at `:60`; `ccec_ccn_size()` at `:62`; `ccec_pub_ctx_size()` at `:72`; `ccec_full_ctx_size()` at `:76`; `ccec_ctx_init()` at `:83`; `ccec_ctx_public()` at `:381`; `ccec_diversify_min_entropy_len()` at `:502`; `ccec_diversify_pub_twin()` at `:526`; `ccec_diversify_priv_twin()` at `:529`; `ccec_ctx_k()` at `:528`; `ccec_cp_prime_bitlen()` at `:575`; `ccec_generate_blinding_keys()` at `:611`; `ccec_blind()` at `:636`; `ccec_unblind()` at `:652`; `ccec_make_pub()` at `:251`; `ccec_get_pubkey_components()` at `:225`; `ccec_get_fullkey_components()` at `:230` (also `ccec_ctx_init()` at `lib/CommonCollabKeyGen.c:217`, `:247`, `:395`, `:426`) |
| `corecrypto/ccmode_factory.h` | `lib/corecryptoSymmetricBridge.h:31` | context types `struct _ccmode_ccm_nonce` at `lib/corecryptoSymmetricBridge.h:92`, `ccccm_ctx` at `:93`, `cccfb_ctx` at `:100`, `cccfb8_ctx` at `:101`, `ccctr_ctx` at `:102`, `ccofb_ctx` at `:103`, and `ccccm_nonce()` at `lib/corecryptoSymmetricBridge.c:441`; mode accessors `ccaes_{ccm_encrypt,ccm_decrypt,cfb_encrypt,cfb_decrypt,cfb8_encrypt,cfb8_decrypt,ofb_crypt}_mode` at `lib/corecryptoSymmetricBridge.c:73-74`, `ccdes_{ctr_crypt,cfb_encrypt,cfb_decrypt,cfb8_encrypt,cfb8_decrypt,ofb_crypt}_mode` at `:78-79`, `ccdes3_{ecb_encrypt,ecb_decrypt,ctr_crypt,cfb_encrypt,cfb_decrypt,cfb8_encrypt,cfb8_decrypt,ofb_crypt}_mode` at `:83-84`, `cccast_{ecb,ctr,cfb,cfb8,ofb,cbc}_{encrypt,decrypt}_mode` at `:88-89`, `ccrc2_{ecb_encrypt,ecb_decrypt,ctr_crypt,cfb_encrypt,cfb_decrypt,cfb8_encrypt,cfb8_decrypt,ofb_crypt,cbc_encrypt,cbc_decrypt}_mode` at `:99-100`, `ccblowfish_{ecb,ctr,cfb,cfb8,ofb,cbc}_{encrypt,decrypt}_mode` at `:104-105` |
| `corecrypto/ccrsa_priv.h` | `lib/CommonRSACryptor.c:35` | `ccrsa_full_ctx_size()` at `:57`; `ccrsa_ctx_m()` at `:90`; `ccrsa_ctx_public()`, `ccrsa_ctx_e()` and `ccrsa_init_pub()` at `:148`; `ccrsa_import_priv_n()` at `:200`; `ccrsa_import_pub_n()` at `:201`; `ccrsa_export_pub_size()` at `:244`; `ccrsa_export_priv_size()` at `:254`; `ccrsa_pub_crypt()` at `:349`; `ccrsa_priv_crypt()` at `:352`; `ccrsa_full_ctx_t` at `:385`; `ccrsa_ctx_zm()` at `:387`; `ccrsa_make_pub()` at `:388`; `ccrsa_make_priv()` at `:421`; `ccrsa_recover_priv()` at `:472`; `ccrsa_get_pubkey_components()` at `:498`; `ccrsa_get_fullkey_components()` at `:502`; `ccrsa_ctx_private_zp()` and `ccrsa_ctx_private_dp()` at `:535`; `ccrsa_ctx_private_zq()` and `ccrsa_ctx_private_dq()` at `:536`; `ccrsa_ctx_private_qinv()` at `:537` |
| `corecrypto/ccwrap_priv.h` | `lib/CommonSymmetricKeywrap.c:30` | `ccwrap_wrapped_size()` at `:57`; `CCWRAP_SEMIBLOCK` at `:62`; `ccwrap_auth_encrypt_withiv()` at `:70`; `ccwrap_unwrapped_size()` at `:104`; `ccwrap_auth_decrypt_withiv()` at `:128` |
| `corecrypto/ccz.h` | `lib/CommonBigNum.c:31` | `ccz` and `ccz_size()` at `:67`; `ccz_init()` at `:71`; `ccz_zero()` at `:80`; `ccz_free()` at `:89`; `ccz_set()` at `:100`; `ccz_bitlen()` at `:109`; `ccz_trailing_zeros()` at `:117`; `ccz_write_uint_size()` at `:125`; `ccz_read_uint()` at `:134`; `ccz_write_uint()` at `:145`; `ccz_read_radix()` at `:155`; `ccz_write_radix_size()` at `:172`; `ccz_write_radix()` at `:184`; `ccz_cmp()` at `:246`; `ccz_cmpi()` at `:254`; `ccz_neg()` at `:262`; `ccz_seti()` at `:271`; `ccz_write_int_size()` at `:283`; `ccz_random_bits()` at `:305`; `ccz_add()` at `:318`; `ccz_addi()` at `:328`; `ccz_sub()` at `:339`; `ccz_subi()` at `:349`; `ccz_mul()` at `:357`; `ccz_muli()` at `:365`; `ccz_divmod()` at `:373`; `ccz_mod()` at `:381`; `ccz_mulmod()` at `:409`; `ccz_expmod()` at `:418`; `ccz_lsl()` at `:429`; `ccz_lsr()` at `:437`; `ccz_is_prime()` at `:449`; `ccz_is_zero()` at `:459`; `ccz_is_negative()` at `:469` |

The 35 headers that exist declare GRAPHYX's own corecrypto API (for example
`ccec.h` has `ccp256_*`), not Apple's names CommonCrypto calls. Those missing
entry points include `ccpbkdf2_hmac()` (`lib/CommonKeyDerivation.c:57`,
`lib/CommonKeyDerivationSPI.c:249`), `ccnistkdf_ctr_hmac()` and
`ccnistkdf_ctr_hmac_fixed()` (`lib/CommonKeyDerivationSPI.c:255`, `:264`),
`ccgcm_set_iv_legacy()` (`lib/corecryptoSymmetricBridge.c:406`), `ccpad_xts_encrypt()`
and `ccpad_xts_decrypt()` (`lib/corecryptoSymmetricBridge.c:361`, `:370`),
`ccpad_pkcs7_encrypt()` and `ccpad_pkcs7_decrypt()` (`:469`, `:475`),
`ccrc4_eay` (`lib/corecryptoSymmetricBridge.c:37`), `cccmac_one_shot_generate()`
(`lib/CommonCMAC.c:40`), `cch2c_p256_sha256_sswu_ro_info()` and its p384/p521
siblings (`lib/CommonECCryptor.c:560`, `:564`, `:568`), `ccec_generate_key()`
(`:171`), `ccec_sign()` (`:433`), `ccec_verify()` (`:451`),
`ccecdh_compute_shared_secret()` (`:492`), `ccdh_generate_key()`
(`lib/CommonDH.c:79`) and `ccdh_compute_shared_secret()` (`lib/CommonDH.c:121`).

Separately from corecrypto, the trial build also needs `<AssertMacros.h>`
(`Libraries/CarbonHeaders/AssertMacros.h`) and `<CommonNumerics/CommonNumerics.h>`
(`Libraries/libcommonCrypto/include/Private/CommonNumerics.h`) on its include
path.

### Clean-room members owner request: recorded export names (2026-12-22) — resolved

Resolved by ADR-149, ADR-150 and ADR-151: the three members are built from
the public manual pages and the callers named in their specs; their
remaining export names stay open. The original request follows.

### Clean-room members owner request: recorded export names (2026-12-22)

`libcache`, `libsystem_coreservices` and `libsystem_sandbox` (ADR-160) have no
published source and no declaration or caller in any pinned tree that gives
their export names (`libcache`: no caller anywhere in `Kernel/xnu`, `Libraries`,
`Services` or `Commands`; `libsystem_coreservices`: the same;
`libsystem_sandbox`: only call sites in `Services/Libnotify` and `Services/configd`
and `objc4`/`dyld` name `sandbox_init`, `sandbox_free_error`, `sandbox_check`
and `sandbox_check_by_audit_token`, and the pinned xnu has no sandbox system
call to implement them against).

To write their specs from allowed sources (ADR-13, ADR-160), we need one of:

- the name lists recorded by the owner's Mac comparison for each dylib
  (34, 18 and 166 names), saved into the repository (a text file per
  library, plain symbol names only, no `.tbd` content), so the spec and the
  Gap section can name them; or
- for `libsystem_sandbox`, an open-source release or pinned source that
  declares `<sandbox.h>` and the sandbox system call it uses.

Until then no real implementation can be written without inventing API names
or guessing kernel interfaces, which the rules forbid.

### What the first step proved

`xnu-headers` (`Manifests/xnu-headers/`, ADR-90) stages what xnu's Makefiles install
for user space: `usr/include` (477 files), `usr/local/include` (106) and
`System.framework/PrivateHeaders` (702 for x86_64, 713 for arm64). The list is
`installhdrs.txt`, 1,368 rows (1,408 since IOKit.framework was added, below) written by `installhdrs-list.sh` from a verbose run of
xnu's own `make installhdrs`, so no row is hand-made; each row carries one of the seven
`unifdef` flag sets xnu uses. Three headers are generated: two by xnu's shell scripts
and `sys/syscall.h` by `forge syscalls header`.

Commands, all run on 2026-12-17 with LLVM 21.1.6 (the `VENDORS` pin's release) and the
stage-1 build tools on `PATH`, each into a new directory under `.scratch/`:

- `FORGE=<forge> Kernel/make.sh x86_64 <run> installhdrs VERBOSE=YES` and the same for
  `arm64`: `make exit 0` both. This is the reference, not part of the build.
- `BUILD_DIR=<dir> XNU_INSTALLHDRS=<run> forge test xnu-headers`: `test: 1 passed, 0
  failed, 0 skipped`, exit 0. With `XNU_INSTALLHDRS` set the test runs `diff -r` between
  the three staged trees and xnu's installed ones for both architectures; all six
  comparisons were empty. Without it (the form CI runs) the test checks that every row
  is staged once and that a probe compiles, and prints that the comparison did not run.
- `forge syscalls stubs Kernel/xnu/bsd/kern/syscalls.master Kernel/xnu/libsyscall MacOSX
  <outputs>`: exit 0. Its `stubs.S` was compared with the 443 stub files
  `create-syscalls.pl` writes for `ARCHS="x86_64 arm64"`, joined in symbol order: `diff`
  exit 0 once the `ZERO_EXTEND`/`SIGN_EXTEND` lines of a stub are sorted (Perl emits them
  in hash order, forge in argument order), and the 13 custom stubs are byte-identical
  (`cmp`, 0 differing). Perl ran on the development machine for this comparison only;
  nothing in the tree runs it.
- `cargo test --locked` in `Tools/forge`: `213 passed; 0 failed`, exit 0. `cargo clippy
  --locked --all-targets -- -D warnings`: exit 0. `cargo fmt --check`: exit 0.
- `forge build -t x86_64-graphyx` and `forge build -t arm64-graphyx` (whole tree): exit 0
  both, five `mach-o ok` lines each, as before this change.
- `Tools/ci/check-layout.sh`, `check-spdx.sh`, `check-host-tools.sh`, `check-quality.sh`
  and `check-format.sh` (with clang-format 18): exit 0 each. `forge vendors check`: exit 0.
  `shellcheck` on the two new scripts: exit 0.

Not verified: `Tools/ci/gates.sh` as a whole, which needs the pinned gate image; CI on
the pull request is that run.

### What the header layer proved

Eleven components now stage headers and nothing else, so that the binaries of the libSystem
family can be compiled against one another (ADR-90, ADR-91). Files staged per target:

| component | from | files |
|---|---|---|
| `AvailabilityVersions` | `Libraries/AvailabilityVersions` (new import, 157.2), 11 templates filled by `forge availability` | 11 |
| `TargetConditionals` | ours, from `Docs/spec/TargetConditionals.md` | 1 |
| `libpthread-headers` | `Libraries/libpthread` | 39 |
| `libplatform-headers` | `Libraries/libplatform` | 26 |
| `libmalloc-headers` | `Libraries/libmalloc` | 10 |
| `libclosure-headers` | `Libraries/libclosure` | 2 |
| `Libc-headers` | `Libraries/Libc`, with the `//Begin-Libc` blocks stripped and `unifdef` run | 185 |
| `dyld-headers` | `Libraries/dyld` | 16 |
| `objc4-headers` | `Libraries/objc4` | 27 |
| `libsyscall-headers` | `Kernel/xnu/libsyscall`: 30 copied, 18 written by `mig` | 48 |

Commands, run on 2026-12-17 with LLVM 21.1.6 and the stage-1 build tools on `PATH`,
each into a new directory under `.scratch/`:

- `BUILD_DIR=<dir> forge build -t x86_64-graphyx xnu-headers AvailabilityVersions
  TargetConditionals libpthread-headers libplatform-headers libmalloc-headers
  libclosure-headers Libc-headers dyld-headers objc4-headers` and the same for
  `arm64-graphyx`: exit 0 both.
- `BUILD_DIR=<dir> forge test sdk-headers`: `ok   sdk-headers`, `test: 1 passed, 0
  failed, 0 skipped`, exit 0. The test builds the ten components for both targets and
  makes six checks per target with `-nostdlibinc -Werror -Wundef`: `TargetConditionals.h`
  agrees with the compiler's own macros and stands without them
  (`-fno-define-target-os-macros`); a file using `API_AVAILABLE`,
  `__OSX_AVAILABLE_STARTING` and the version macros compiles; no `@@` directive is left in a generated header; no
  `//Begin-Libc` line is left in a staged one; and a C file that includes 34 Libc,
  pthread, malloc, Block and `os/` headers compiles.
- Libc's staged headers against Apple's own `xcodescripts/headers.sh`, run once on the
  development machine into a scratch directory as a reference: of its 163 files for
  user space, 0 differ and 0 are missing, for x86_64 and for arm64 (`cmp` per file).
  The other 22 staged files come from the Xcode project's header phases, which the
  script does not cover. Its one `Kernel.framework` header is left out.
- `cargo test --locked` in `Tools/forge`: `222 passed; 0 failed`, exit 0. `cargo clippy
  --locked --all-targets -- -D warnings`: exit 0. `cargo fmt --check`: exit 0.
- `forge build -t x86_64-graphyx` and `forge build -t arm64-graphyx` (whole tree): exit 0
  both, five `mach-o ok` lines each.
- `Tools/ci/check-layout.sh`, `check-spdx.sh`, `check-host-tools.sh`, `check-quality.sh`,
  `check-format.sh` (clang-format 18) and `check-vendored-licenses.sh`: exit 0 each.
  `forge audit license`: `license audit OK: 56 manifests`, exit 0. `shellcheck` on the new
  scripts: exit 0.
- `forge vendors check`: `vendors gate OK: 27 vendored trees match their pins; 34
  provenance files match VENDORS`, exit 0. `Tools/fetch/distribution-tags.sh`: `34
  pinned, 25 match the release, 9 outside it, 0 mismatched`, exit 0; the new row is
  `availabilityversions AvailabilityVersions-157.2 … ok`.
  `Tools/ci/check-crate-licenses.sh`: exit 0. `Tools/ci/check-commit-subjects.sh
  origin/darwin-clean..HEAD`: exit 0.
- `BUILD_DIR=<dir> forge test` (every test): `test: 94 passed, 12 failed`, exit 1, on
  the development machine. Four of the twelve (`header-edit`, `same-layer-acyclic`,
  `unselected-target`, `forge-negative`) build fixture trees that forge only recognises below
  a `build/` directory; run as CI runs them, `forge test header-edit same-layer-acyclic
  unselected-target forge-negative` without `BUILD_DIR`: `test: 4 passed, 0 failed`,
  exit 0. The other eight need what that machine lacks: `boot-smoke` qemu, `boot-t0`
  an `ld` that is lld, and six `libcc_kext_*` tests a cross gcc and qemu-user. None of
  the eight reads a file this change touches.

`libsyscall-headers` came after the ten above; its commands, same day and same tools:

- `mig` for the seventeen interfaces `xcodescripts/mach_install_mig.sh` lists for macOS
  and for `servers/netname.defs`, with the script's arguments: exit 0 each. The
  headers are the same bytes for `-arch i386`, `armv7`, `x86_64` and `arm64` (`diff
  -rq` empty), so one generate step per header serves both targets.
- `forge syscalls mig-attributes` against Apple's `xcodescripts/filter_mig.awk` on those
  eighteen headers: `cmp`, 0 differ. awk ran on the development machine for this
  comparison only; nothing in the tree runs it. The seventeen staged mig headers equal
  that reference for both targets (`cmp`, 0 differ).
- `BUILD_DIR=<dir> forge build -t x86_64-graphyx <the eleven components>` and the same
  for `arm64-graphyx`: exit 0 both; 48 files staged by `libsyscall-headers` each.
- `BUILD_DIR=<dir> forge test sdk-headers xnu-headers`: `ok   sdk-headers`, `ok
  xnu-headers`, `test: 2 passed, 0 failed, 0 skipped`, exit 0. `sdk-headers` now makes
  eight checks per target (`sdk-headers: 16 passed, 0 failed`): the two added are
  `mach.c`, which includes `<mach/mach.h>`, `<mach/mach_vm.h>`, `<unistd.h>`,
  `<spawn.h>`, `<malloc/malloc.h>`, `<libproc.h>` and `<servers/netname.h>` and calls
  through two of the mig prototypes, and that no two components stage the same path.
- Each of the 37 headers it stages under `usr/include` compiled alone for both
  targets, with one exception:
  `<mach/mach_eventlink.h>` includes `mach/mach_eventlink_types.h`, which xnu installs
  only under `System.framework/PrivateHeaders`. That is Apple's layout, not a missing
  file.
- `cargo test --locked` in `Tools/forge`: `223 passed; 0 failed`, exit 0. `cargo clippy
  --locked --all-targets -- -D warnings`: exit 0. `cargo fmt --check`: exit 0.
- `forge build -t x86_64-graphyx` and `-t arm64-graphyx` (whole tree): exit 0 both, five
  `mach-o ok` lines each. `forge test header-edit same-layer-acyclic unselected-target
  forge-negative`: `test: 4 passed, 0 failed`, exit 0.
- `Tools/ci/check-layout.sh`, `check-spdx.sh`, `check-host-tools.sh`, `check-quality.sh`,
  `check-format.sh` and `check-vendored-licenses.sh`: exit 0 each. `forge audit license`:
  `license audit OK: 57 manifests`, exit 0. `forge vendors check`: exit 0.

Not verified:

- That `forge availability` writes byte for byte what Apple's Python script writes. The
  script was read, not run. What was checked: the unit tests, the compile probes above,
  the SDK version hash the port computes (93585900) and one value of the dyld table
  (`dyld_fall_2023_os_versions`).
- The header set against a macOS SDK (GAP-71).
- `Tools/ci/gates.sh` as a whole; CI on the pull request is that run.

### What the libplatform subset proved

- `libplatform` builds through forge as `libsystem_platform.dylib` for x86_64 and arm64
  (`Manifests/libplatform`, ADR-100): the Phase 0 source subset links with no undefined
  symbol and exports the `_platform_*` string primitives, `OSAtomic*` (arm64),
  `_simple_getenv` and the timingsafe enable/restore pair (current version 375.120.2,
  the vendor pin's). Committed; `BUILD_DIR=<new dir> forge test libplatform`:
  `test: 1 passed, 0 failed` (`libplatform: 8 passed, 0 failed`).
- Omitted, each listed in the manifest with the phase it waits for: `init.c` and
  `simple/asl.c` (`<os/alloc_once_private.h>` lives in the unbuilt libSystem tree);
  `os/lock.c`, `os/semaphore.c`, `os/alloc_once.c`, `os/security_config.c`,
  `os/apt_private.c`, `os/script_config.c`, `simple/log_simple.c`, `simple/string_io.c`,
  `ucontext/getmcontext.c`, `cachecontrol/generic/cache.c` (libsystem_kernel mach
  interfaces, commpage, or Libc's signal calls); `atomics/arm64/OSAtomic.c` (ptrauth).
- Flags follow existing tree precedents: `-Wno-availability` (bridgeOS macro in
  `platform/string.h`/`os/security_config.h`, as libsyscall's gethostuuid.c),
  `-fno-stack-protector` (as libsyscall), `-fno-builtin`, `-Wno-int-conversion`.
- libclosure now builds for both targets (ADR-104), so `runtime.cpp` no longer
  blocks on libc++ headers; compiler-rt builtins now build (ADR-105); Libc and msun are next.
- libpthread and libmalloc compile against libc headers and link with
  `-undefined dynamic_lookup` until dyld and Libc are built, which is Phase 2.

#
### libpthread and the libplatform extension (2026-12-18)

libpthread builds for both targets and `forge test libpthread` passes (6 checks); see
ADR-101 and ADR-102. libplatform adds its init, simple/log, security-config,
script-config and lock/semaphore/once sources and builds both arches.
`Manifests/libSystem-headers` stages `<os/alloc_once_private.h>`. arm64 links
libpthread with `-undefined dynamic_lookup` until dyld is built (it imports
getsectiondata and `__dyld_register_for_bulk_image_loads`).

### libmalloc (2026-12-18)

libmalloc builds for both targets and `forge test libmalloc` passes (6 checks); see
ADR-103. It depends on `libcorecrypto` (the clean-room SHA-2 of `Kernel/libcc_kext`
is the only `ccsha256_di`), stages stand-ins for the DTrace provider header,
`ptrcheck.h` and `os/feature_private.h`, and takes one nano patch for arm64.
Both arches link with `-undefined dynamic_lookup` until dyld and Libc exist.
`mach-o/getsect.h` now lives in `Manifests/libSystem-headers/include/` for both
libpthread and libmalloc.

### compiler-rt (2026-12-18)

compiler-rt builds for both targets and `forge test compiler-rt` passes (6 checks);
see ADR-105. The builtins come from a sparse import of LLVM 21.1.6
(`compiler-rt/lib/builtins`), link against libsystem_platform with
`-undefined dynamic_lookup` until dyld and Libc exist, and omit the Darwin
exclusions, BF16/SME/atomic sources and `aarch64/emupac.cpp`. Libc and msun are
next.

### The start-up closure (2026-12-26)

libSystem.B and its members have no unresolved import on either target, and libSystem calls
the start-up and fork hook of every member it has (ADR-184). `Manifests/known-gaps.toml` has
no entry (ADR-198). `forge check-links` now also holds every link stub to the
library it stands for, which found stubs giving arm64 the x86_64-only names; `forge stub` reads
the targets of each list. None of this has run on GRAPHYX yet: no root file system holds
`/usr/lib/dyld` and libSystem.

## What is known to be missing for the milestone

- The availability table past macOS 14.3 is ours, not Apple's (ADR-94). Commands,
  2026-12-17: `BUILD_DIR=<new dir> forge test sdk-headers`: `test: 1 passed, 0 failed`,
  exit 0; its run is now ten checks per target (`sdk-headers: 20 passed, 0 failed`):
  `mach/exclaves.h` compiles, and the set numbers of `VersionMap.h` increase with fall
  2024 and fall 2025 holding the releases xnu's `machine_task.c` and `kern_sysctl.c`
  give them; `availability.c` and `libc.c` now also check `__MAC_26_4`, the `xros`
  name and `REG_USEBYTES`. Run by hand on the unpatched build, the set check exits 1.
  `forge vendors check` and `forge audit license`: exit 0; whole-tree `forge build` for both
  targets: exit 0, five `mach-o ok` lines each. The table: three patches
  in `Manifests/AvailabilityVersions/patches` add the `xros` name, the releases from
  macOS 14.4 to 26.5 and one version set per release. The release numbers come from
  Apple's public release history; the set numbers continue Apple's pattern and are not
  checked against Apple's own table, which is not published. bridgeOS stays at 8.3.
  Not verified: the visionOS, watchOS and DriverKit point releases against an SDK
  (GAP-71).
- Two headers of the staged set do not compile yet, each for a header another
  project installs: `<mach-o/dyld.h>` waits for `<mach-o/loader.h>`, which cctools
  installs; `<math.h>` waits for Libm.
- A generate step has no dependency file, so ninja does not know that a `.defs` file
  includes others. A build directory reused across an xnu re-pin could keep a stale mig
  header; a fresh directory per run (AGENTS.md) does not.
- libsystem_platform is not built yet. forge can now give sources per target (ADR-97),
  and `<AppleFeatures/AppleFeatures.h>` is ours (`Libraries/AppleFeatures`,
  `Docs/spec/AppleFeatures.md`). A trial manifest read from libplatform's xcconfig
  files (not committed) compiles most sources for both targets; still missing:
  `os/alloc_once_private.h` (in no pinned tree), `architecture/arm/asm_help.h` (the
  published xnu has only its Makefile), `mach-o/loader.h` (cctools'; xnu carries a
  kernel copy), and two files that clang 21 rejects for int conversions
  (`ucontext/generic/makecontext.c`, `atomics/init.c` on arm64; `os/lock.c` on both).
  Commands, 2026-12-17: `cargo test --locked` in `Tools/forge`: `228 passed; 0 failed`,
  exit 0; clippy `-D warnings` and `fmt --check`: exit 0.
- libplatform publishes no Xcode project. Its install list is read from its xcconfig
  files and directory layout, so it is inferred, not transcribed.
- clang 21 does not know the `bridgeos` availability platform and warns on it
  (`-Wavailability`); Apple's headers name it. The test leaves it out of its own
  probe; a build that turns the warning into an error will need the flag off.

- GAP-71. The milestone asks for each library's exported symbols to be compared with
  the macOS 26 SDK's `.tbd` files. ADR-13 keeps Apple's SDK out of the repository and
  out of the build. Since 2026-12-22 it allows a check run on a Mac, against the SDK
  installed there, that records only the names that differ. Still open: the tool, which
  takes the SDK path as an argument and is not started; and a rerun with it of the
  comparisons in `Docs/spec/libsystem_c-exports.md` and
  `Docs/spec/libsystem_m-exports.md`, because no record says which copy of the SDK they
  used.
- (Superseded: libsyscall now builds through forge, see the libsystem_kernel entry.)
  libsyscall was not built yet, but its sources were compiled by hand as a trial on
  2026-12-17: the 150 C and assembly files of its two targets (the list is read from
  `Libsyscall.xcodeproj`), with the flags of `Libsyscall.xcconfig` and the staged
  headers, private ones first. 139 compiled for x86_64 and 138 for arm64 (`clang`
  exit 0 each); the commands are not in the tree. What the others need:
  - `-Wno-int-conversion` (the project sets `CLANG_WARN_INT_CONVERSION = NO`; clang 21
    makes the conversion an error): six files.
  - `<architecture/i386/asm_help.h>` and `<arm64/machine_machdep.h>`: xnu installs
    both into Kernel.framework, which `xnu-headers` leaves out (it is the SDK of a
    kernel extension). `<IOKit/IOReturn.h>` was the third; it is now staged (below).
  - `<ptrcheck.h>`: a header of Apple's clang that LLVM 21.1.6 does not ship; xnu
    carries a copy in `EXTERNAL_HEADERS`.
  - `<os/log.h>`: libsystem_trace's header, which Apple does not publish: done. It is
    ours now (ADR-95, `Docs/spec/os-log.md`, `Libraries/libsystem_trace`).
  - `SPI_AVAILABLE(…, xros(26.4))` in `mach/exclaves.h`: done. The extended table
    (ADR-94) names `xros`, and the `sdk-headers` test now compiles `mach/exclaves.h`.
  forge can now say the rest of that build (ADR-93): the project's header directories,
  the private headers ahead of the public ones, per-file flags, and `.s` files through
  the preprocessor. `cargo test --locked` in `Tools/forge`: `224 passed; 0 failed`, exit
  0; `cargo clippy --locked --all-targets -- -D warnings`: exit 0; whole-tree `forge
  build` for both targets: exit 0, five `mach-o ok` lines each.
- `xnu-headers` now also stages the 40 headers xnu installs into IOKit.framework
  (14 public, 26 private), at `IOKit.framework/Headers` and `PrivateHeaders`, and forge
  searches a dependency's staged frameworks with `-F`, so `<IOKit/IOReturn.h>`
  resolves. The list was rewritten by `installhdrs-list.sh` from the same make run:
  40 rows added, none changed or removed (`diff`). Commands, 2026-12-17:
  `XNU_INSTALLHDRS=<run> BUILD_DIR=<dir> forge test sdk-headers xnu-headers`: `test:
  2 passed, 0 failed`, exit 0, with the five staged trees per architecture equal to
  xnu's own (`diff -r`). `cargo test --locked`: `224 passed; 0 failed`, exit 0;
  clippy and `fmt --check` exit 0; whole-tree `forge build` both targets exit 0, five
  `mach-o ok` lines each; layout, SPDX, host-tool, quality and format gates and
  `shellcheck` exit 0.
- forge's `mig` rule writes the client side of a `.defs` file only, and the server side
  where a manifest's `mig_server` names it (ADR-95). Dependencies' headers are searched
  with `-isystem`, their frameworks with `-iframework`, and the include scan resolves
  headers a declared dependency stages through its install list. `os/log.h` is ours
  (`Libraries/libsystem_trace`, BSD-2-Clause, from `Docs/spec/os-log.md`); the
  `sdk-headers` test compiles it and checks that `os_log` puts its format in
  `__TEXT,__os_log`. Commands, 2026-12-17: `cargo test --locked` in `Tools/forge`: `226
  passed; 0 failed`, exit 0, three runs; clippy `-D warnings` and `fmt --check`: exit
  0; `BUILD_DIR=<new dir> forge test sdk-headers`: `test: 1 passed, 0 failed`, exit 0
  (`sdk-headers: 22 passed, 0 failed`); whole-tree `forge build` for both targets: exit 0,
  five `mach-o ok` lines each; layout, SPDX, quality, format, host-tool and
  vendored-licence gates, `forge vendors check`, `forge audit license` and `shellcheck`:
  exit 0.
- `libsystem_kernel.dylib` builds from xnu's libsyscall for both targets
  (`Manifests/libsyscall`, ADR-96): install name `/usr/lib/system/libsystem_kernel.dylib`,
  current version 12377.121.6, compatibility version 1.0.0, umbrella System, no
  library loaded and no undefined symbol; 1,564 exported symbols on x86_64 and 1,566 on
  arm64. `mach/err_iokit.sub` takes its USB and FireWire error codes from Apple's
  IOUSBFamily-560.4.2 and IOFireWireFamily-492, now pinned in `Kernel/Extensions`,
  which pull in CoreFoundation's, IOKitUser's, CarbonHeaders' and libdispatch's
  headers; each is a header component read from its project's build files.
  CarbonHeaders-18.1 and libdispatch-1542.100.32 are new imports. Commands,
  2026-12-17: `BUILD_DIR=<new dir> forge build -t x86_64-graphyx libsyscall` and the
  same for `arm64-graphyx`: exit 0, `mach-o ok: libsyscall/libsystem_kernel.dylib
  (MH_DYLIB, X86_64)` and `(MH_DYLIB, ARM64)`; `BUILD_DIR=<new dir> forge test
  libsystem_kernel`: `test: 1 passed, 0 failed`, exit 0 (`libsystem_kernel: 10
  passed, 0 failed`: identity, no library loaded, nothing undefined, the system call
  and Mach exports, and `_mach_errors`, per architecture). `cargo test --locked` in
  `Tools/forge`: `227 passed; 0 failed`, exit 0; clippy `-D warnings` and `fmt --check`:
  exit 0. The export set has not been compared with the macOS 26 SDK (GAP-71).
- The libc++ headers and static `libc++`/`libc++abi` archives that dyld and objc4 compile
  against are now in the tree (`Libraries/libcxx`, `Libraries/libcxxabi`, ADR-132); stage 1
  still builds clang and lld only.
- CoreFoundation.framework (macOS 26.5 parity, ADR-174 to ADR-181, ADR-198) runs on GRAPHYX:
  `Tests/images/userland/corefoundation.c` is one of the programs `Tests/boot/smoke-userland.sh`
  starts on x86_64 and arm64. It keeps its own retain counts instead of Swift's, loads
  `libicucore.A.dylib` and `libSystem.B.dylib`, and has no unresolved symbol
  (`Manifests/known-gaps.toml` lists none). `libicucore.A.dylib` is Apple's ICU 78.1 with its
  data (ADR-197) and `libc++.1.dylib` is shared (ADR-196). The file and volume properties of
  CFURL are ours (`Manifests/CoreFoundation/src/CFURLResource.m`). Parity counts are at the top
  of `Docs/spec/CoreFoundation-exports.md`, checked by `Tools/ci/exports.sh`; what is missing is
  in `Docs/spec/CoreFoundation-26.5.md`: CFXML's parser, CFFileSecurity, CFUserNotification,
  CFStringTokenizer, bridging to Objective-C, and what needs `cfprefsd` or Launch Services.
- A2 shell step 1 (2026-12-26): `libtermcap.dylib` (4.4BSD-Lite termcap) and
  `libedit.3.dylib` (apple libedit-65, ADR-190) build for x86_64 and arm64, and
  `/bin/sh` from `Commands/shell_cmds/sh` builds and links them for both targets
  with stock LLVM 21; `forge image -t <arch>-graphyx userland` includes all three
  (43 Mach-O files). `Tests/images/userland/init.c` runs `sh -c 'echo sh-ok'` and
  `Tests/boot/smoke-userland.sh` expects `sh-ok` and `init: sh exited with 0`. Not
  yet booted here: the boot smokes are left to CI with the pinned LLVM.
- A2 shell step 2 (2026-12-26): ncurses-79 replaces libtermcap (ADR-191). It builds
  `libncurses.5.4.dylib` (wide, install name `/usr/lib/libncurses.5.4.dylib`);
  libedit-65 links it with `WIDECHAR` and hides its private symbols
  (`Libraries/libedit/unexports`, checked by `Tools/ci/libedit-exports.sh`); `/bin/sh`
  builds without `-Wno-` flags. `forge tic` builds `/usr/share/terminfo` (2,611
  files) with the host `tic -x` and dropped the 22 uppercase names until ADR-195. (The built-in
  in-memory C.UTF-8 locale was replaced by generated locale data; see step 2b.)
  `Tests/images/userland/shell-edit.c` drives `/bin/sh -i` over the console with
  TIOCSTI (8 checks: insert, cursor-left, UTF-8 insert and erase, history recall,
  delete, backspace, exit); `sh-suite.c` runs the 467 FreeBSD sh tests installed at
  `/usr/share/sh-tests` (staged by `forge stage`, mirrored so removed tests leave
  the image) and fails any test that does not pass unless it is named in its fixed
  skip table (ADR-193).
  `forge build` of Libc, sh, test-shell-edit and test-sh-suite and `forge image
  userland` exit 0 for x86_64 and arm64; the images (`userland-11`, `userland-8`)
  carry `/bin/sh-suite`, `/bin/shell-edit`, 2,611 terminfo files and 517 test files.
  `smoke-userland.sh` expects the suite summary and `0 of 10 programs failed`.
  ADR-192 records how one Commands tree builds many command components.
- A2 shell step 2b (2026-12-27): real LC_CTYPE data replaces the built-in C.UTF-8
  rune locale (ADR-193). `forge ctype` generates the 56,688-byte LC_CTYPE binary
  from Unicode 17.0.0 data vendored under `Tools/forge/data/unicode` (UnicodeData,
  EastAsianWidth, emoji-data, LICENSE, PROVENANCE) with `Tools/forge/src/ctype.rs`
  (3 unit tests); tab, upper, lower, alpha, rune and width tables come from it.
  `Tests/images/userland/image.toml` installs it at the macOS paths
  `/usr/share/locale/C.UTF-8/LC_CTYPE` and `/usr/share/locale/en_US.UTF-8/LC_CTYPE`;
  Libc's own `__setrunelocale` loads it, and patch 0009 is dropped from
  `Manifests/Libc/patches/series`. `Tests/images/userland/locale.c` (`/bin/locale`,
  listed in `init.c` and `smoke-userland.sh`) checks é, ñ, Hindi (width 1), Chinese
  (width 2), combining marks and emoji. `sh-suite.c` holds a fixed table of 68
  allowed skips, each with its reason, and fails on any other skip. `forge build`
  of Libc, libSystem, sh, test-locale, test-sh-suite and test-shell-edit and
  `forge image userland` exit 0 for x86_64 and arm64; the images (`userland-13`,
  `userland-10`) carry `/bin/locale` and both LC_CTYPE files, plus 46 Mach-O files.
  Gates on this tree: `forge vendors check` OK (45 trees, 53 provenance), `forge
  audit license` OK (134 manifests), check-format OK (clang-format 18.1.8),
  check-spdx OK, check-host-tools OK (491 files), check-vendored-licenses OK,
  shellcheck exit 0, `cargo test` for Tools/forge 264 passed, 0 failed.
  Not run here: the QEMU boot of the new smokes (CI's boot job runs them), and the
  sh-suite skip table was checked with a host model of the guest image, not in it.
- A2 shell step 3 (2026-12-27): the shell and its commands run on GRAPHYX, on x86_64 and
  arm64, under QEMU (ADR-194, ADR-195). `Tests/boot/smoke-userland.sh` starts 13 programs
  and every one exits 0: `sh-suite` runs FreeBSD's 467 tests of `sh`, of which 6 are
  skipped by name and none fails; `shell-edit` types at the console (8 checks, Delete
  among them); `locale` checks the UTF-8 locales (70); `commands` checks the options that
  scripts use (37); `tmpfs` checks `/private/tmp` (240). The image has 20 commands, among
  them `ls`, `cat`, `rm`, `grep`, `ps`, `dd`, `id` and `wc`. *Not yet:* `libutil`'s
  `realhostname` waits for the resolver.
- A2 shell step 4 (2026-12-28): job control of the interactive shell (ADR-202).
  `/bin/job-control` plays the user on pseudo-terminals and on the console: which process
  group has the terminal and which one each key reaches, `jobs`, `fg`, `bg`, `wait`, `kill`
  and the names of jobs, background reads and writes, terminal modes, 40 jobs at once, and
  what a hangup does. The image has `stty`, `tty`, `kill`, `killall`, `nice`, `renice` and
  `nohup`, and `Tests/boot/smoke-userland.sh` starts 15 programs on x86_64 and arm64.
- xnu (2026-12-28): two faults in signals that `job-control` met. A process that stopped
  itself could stay asleep after SIGCONT (ADR-203), and `sigsuspend` could return without a
  signal, after which the next job of the shell had every signal blocked (ADR-204).
  `processes` checks both.
- x86_64 on more than one processor (2026-12-29, ADR-360 to ADR-379): xnu starts the
  processors that the MADT lists. `Tests/boot/smoke-xnu-smp.sh` ran `/bin/stress` on 1,
  2, 4 and 8 processors under QEMU, twice more on 4, and then the 17 programs of
  `smoke-userland.sh` on 4: no check failed, and 4 processors did 3.7 to 4 times the work
  of one. *Not yet:* a processor that never answers (ADR-365).
  A signal could leave the waiters of a read-write lock asleep for good; that is fixed in
  `Pthread.kext` (ADR-205), and 24 boots on 4 processors had no thread left behind.
- arm64 on more than one processor (2026-12-30, ADR-570 to ADR-580): the loader starts each
  processor of the device tree once and names those that answered, by their MPIDR, and xnu
  starts them. `/bin/stress` passes under QEMU on 1, 2, 4 and 8 processors.
  The disk, APFS, network and launchd tests pass on 4, and the machine restarts and turns
  itself off from there. `Tests/boot/smoke-xnu-arm64-cpus.sh` has processors that are
  refused, silent and out of range, MPIDRs out of order, and `cpus=2`. *Not yet:* a run on
  hardware or on an arm64 host, which orders memory less strictly than QEMU here
  (ADR-578), and device interrupts on other processors than the first (ADR-577).
