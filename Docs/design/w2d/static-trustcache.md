<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2 lane B: the static trust cache handoff (x86_64)

How a static trust cache reaches xnu-12377.121.6 on each architecture, why the
x86_64 boot printed `unable to find chosen/memory-map in the device tree: -1`, and
what GRAPHYX now hands over (ADR-165). [V] = verified by reading the cited source in
`Kernel/xnu` (pristine) or by a command run in the lane; [I] = inference.

## 1. The consumer: `load_static_trust_cache()`

- Boot order [V]. `kernel_bootstrap_thread` calls `PE_init_iokit()`
  (`osfmk/kern/startup.c:802`), then `trust_cache_runtime_init()` (`:867`) and
  `load_static_trust_cache()` (`:870`). Image4 registers the Image4 and AMFI
  interfaces inside `PE_init_iokit` as a Kernel External Component (ADR-127), so
  both exist when the trust cache code runs.
- The lookup [V] (`bsd/kern/kern_trustcache.c:1166-1302`):
  1. `SecureDTLookupEntry(NULL, "chosen/memory-map", ...)` (`:1183`); on failure it
     prints `unable to find chosen/memory-map in the device tree: %d` and returns
     (`:1184-1187`): no static cache, no panic.
  2. `SecureDTGetProperty(memory_map, "TrustCache", ...)` (`:1189`); the property must
     be exactly `sizeof(DTTrustCacheRange)` or xnu panics (`:1191-1194`).
     `DTTrustCacheRange` is `{vm_offset_t paddr; size_t length;}`, 16 bytes on both
     64-bit targets (`bsd/sys/trust_caches.h:60-63`).
  3. `paddr` is a physical address: `phystokv()` maps it, through the physmap on
     x86_64 (`kern_trustcache.c:1141-1162`, `PHYSMAP_PTOV_check` panics past
     `physmap_max`) and the arm64 `phystokv` otherwise (`:1136-1139`).
  4. The range starts with `trust_cache_offsets_t` = `{uint32_t num_caches;
     uint32_t offsets[];}` packed (`trust_caches.h:66-72`); each offset is from the
     start of that structure. A zero length with caches, or a non-zero length with no
     caches, panics (`kern_trustcache.c:1201-1212`), as do overflowing or
     out-of-range offsets (`:1214-1241`).
  5. Module 0 is always `kTCTypeStatic` (`:1246-1250`); a second one is static only
     with `CONFIG_SECOND_STATIC_TRUST_CACHE` and `allowSecondStaticTC`
     (`:1252-1257`); the rest are engineering caches, skipped unless
     `allowEngineeringTC` (`:1259-1268`). Each module is handed to
     `amfi->TrustCache.loadModule(runtime, type, tc, addr, region_end - addr)`
     (`:1270-1274`): the buffer runs to the end of the whole range, not to the next
     module. A static module that fails to load panics with
     `failed to load static trust cache module: %u` (`:1276-1283`).
- Without a code signing monitor (x86_64 has none; `CONFIG_SPTM`/PPL are arm64)
  everything goes through the AMFI interface (`kern_trustcache.c:564-591` checks
  `img4if`, `amfi` and `amfi->TrustCache.version`). The patchseries `trustcache-api`
  (the `TrustCache/API.h` contract) and `trustcache-runtime`
  (`bsd/kern/trustcache_runtime.c`: `trustCacheInitializeRuntime` and the per-type
  load policy `TCTypeConfig[]`) supply the closed TrustCache library's two
  kernel-side names; loading and querying are Image4's (`loadModule`, `load`,
  `query`, `Kernel/Extensions/Image4/src/Image4Support.c`).

## 2. Why the lookup returned -1 on x86_64

- `SecureDTLookupEntry` returns `kError` (-1, `pexpert/pexpert/device_tree.h:127`)
  first of all when `DTInitialized` is 0 (`pexpert/gen/device_tree.c:452-459`).
- On x86_64 the flattened tree is set up by `PE_init_platform`
  (`pexpert/i386/pe_init.c:215` takes `deviceTreeP` through `ml_static_ptovirt`,
  `:262` calls `SecureDTInit`), and the loader's tree has `/chosen/memory-map` with
  `DeviceTree` and `RAMDisk` (`Boot/loader/main.c`).
- `PE_init_iokit` (`pexpert/i386/pe_init.c:114`) calls `InitIOKit(deviceTreeHead)`
  (`:193`) → `IOPlatformExpertDevice::init` (`iokit/Kernel/IOPlatformExpert.cpp:2084-2089`)
  → `IODeviceTreeAlloc` (`iokit/Kernel/IODeviceTreeSupport.cpp:113`). That finds
  `/chosen/memory-map` `DeviceTree` (`:189-192`) and sets
  `freeDT = foundDTNode && !SecureDTIsLockedDown()` (`:194`).
  `SecureDTIsLockedDown()` is `true` only with `CONFIG_SPTM`, or with KTRR/CTRR
  when the tree lies in front of the kernel (`device_tree.c:247-268`); on x86_64 it
  is `false`. So IOKit copies every node into the `IODeviceTree` plane
  (`MakeReferenceTable(..., freeDT)`), then calls `SecureDTInit(NULL, 0)` (`:256`),
  which clears `DTInitialized` (`device_tree.c:236-245`), and frees the tree's pages.
- `load_static_trust_cache` runs after that (`startup.c:802` before `:870`), so the
  flattened lookup fails with -1 although the loader published the node. This is
  the line the S06/S12 notes quoted. There was no `TrustCache` property either,
  and stock xnu says so in a comment, "x86_64 devices aren't expected to have
  trust caches" (`kern_trustcache.c:1200`).
- The free itself was broken [V]. `dtMap` is `vm_offset_t *`
  (`IODeviceTreeSupport.cpp:124`) but only an 8-byte property is accepted
  (`:189-192`), so the loader's `{u32 paddr, u32 size}` was read as
  `dtMap[0] = paddr | size << 32` and `dtMap[1]` = the next 8 bytes of the flattened
  tree (the following property's name). `IODTFreeLoaderInfo` (`:257`, `:360-376`)
  then handed `ml_static_mfree` a nonsense range, which freed and unmapped live
  kernel memory when it happened to be mapped. That was the intermittent panic in
  `IODeviceTreeAlloc` (`kfree_type_impl_internal`, `pmap_pv_remove ... null
  pv_list`, `OSSymbolPool::findSymbol`) the lane saw in about 1 boot in 4 once the
  `TrustCache` property moved the bytes; it predates the lane.
- Fix (ADR-165): the loader publishes no `DeviceTree` entry. `foundDTNode` and
  `freeDT` are then false, IOKit references the tree in place, the flattened tree
  stays initialized, and `load_static_trust_cache`'s stock `SecureDTLookupEntry`
  finds `/chosen/memory-map` `TrustCache`. The tree's arena pages are never given
  back, which costs a few pages. No xnu change is needed.
- arm64 [V]: the tree is set up in `pexpert/arm/pe_init.c:432,468`; with SPTM or
  KTRR/CTRR it is locked down, `freeDT` is false, and the flattened tree stays
  readable for the whole boot. `arm_vm_init.c:1313-1347` also reads
  `/chosen/memory-map` `TrustCache` early, to fold the region into `EXTRADATA`
  (read-only after lockdown): it must lie below `segLOWEST`, directly after the
  device tree when the tree is in `EXTRADATA`, or a RELEASE kernel panics
  (`TrustCache region is in an unexpected place`). An arm64 loader must therefore
  place the trust cache in front of the kernel, after the tree (BUG-06 lane) [I: not
  exercised; there is no arm64 xnu link yet].

## 3. The other consumers on x86_64

- Exec [V]. `load_code_signature` (`bsd/kern/mach_loader.c:3883-3899`) adds the main
  binary's signature with `ubc_cs_blob_add`; that calls every MAC policy's
  `mpo_vnode_check_signature` (`bsd/kern/ubc_subr.c:4864`); a policy that fails
  makes `load_code_signature` return `LOAD_FAILURE` (see Enforcement below). A policy that sets
  `CS_PLATFORM_BINARY` makes the blob a platform binary (`ubc_subr.c:4889-4894`). On
  macOS that policy is the closed AMFI kext; stock x86_64 xnu has no exec-time trust
  cache lookup of its own. The only other kernel caller of `query_trust_cache` is
  the shared-region check in `bsd/vm/vm_unix.c:1623`.
- Enforcement [V]. A refusal there does not stop the exec by itself: when
  `load_code_signature` fails, `load_machfile` prints `load code signature error`
  and carries on unless `cs_process_global_enforcement()` (`mach_loader.c:1771-1779`),
  which is off by default outside `SECURE_KERNEL` configurations
  (`bsd/kern/kern_cs.c:124-132`; macOS opts processes in one by one). Observed: a T0
  whose cdhash was in no cache was refused by the policy and still ran and exited
  42. What does fail an exec is a MAC policy that asks for a label update
  (`mpo_cred_check_label_update_execve`, `kern_exec.c:7546`) and returns an error
  from `mpo_cred_label_update_execve`, which runs after `load_machfile`
  (`exec_handle_sugid`, `kern_exec.c:2354,7642-7668`): xnu sets `ip_mac_return` and
  fails the exec (`kern_exec.c:8599-8606`) with the exit reason
  `OS_REASON_EXEC`/`EXEC_EXIT_REASON_SECURITY_POLICY`; for pid 1 that is the
  panic `unexpected SIGKILL of launchd with reason -- namespace 9 code 0x8`
  (`bsd/kern/kern_sig.c:2088`, observed).
- Page size [V]. `cs_validate_codedirectory` accepts a `pageSize` of 12 (4 KiB) or
  the kernel's `PAGE_SHIFT` only (`ubc_subr.c:369-371`); x86_64's is 12, so a
  16 KiB-page CodeDirectory (what `forge codesign` wrote before) is refused there.
- Header size [V]. A v0x20100 CodeDirectory carries `scatterOffset` at byte 44
  (`osfmk/kern/cs_blobs.h:231`) and xnu reads it (`ubc_subr.c:396`); `forge codesign`
  wrote a 44-byte header, so the identifier's first bytes became a scatter offset
  and xnu printed `unable to create a validated cs_blob object: 85` (EBADEXEC). It
  now writes 48 bytes.

## 4. What GRAPHYX hands over now (ADR-165)

- Build [V: gates.sh, run locally]. `Tests/boot/t0/run.sh` links T0; a copy is
  ad-hoc signed by `forge codesign` (4 KiB pages for x86_64, 16 KiB otherwise) and
  `forge codesign --cdhash` prints its cdhash, SHA-256 of the CodeDirectory truncated to
  20 bytes. `Tools/tcsign` (BSD-2-Clause, links Image4's own `sha512.c`,
  `ed25519.c` and `trustcache.c`) builds a TCHE v1 image with that cdhash
  (SHA-256, platform flag) and signs it with an Ed25519 key it generates for this
  one build (key id 2); it writes the public half as `tc_build_key.h`, never the
  seed. Image4 is compiled with that header (`--include`, `--define
  TC_HAVE_BUILD_KEY=1`), so the kext accepts the production key (key id 1) and
  this build's key, and nothing else. With the production seed (`tcsign build
  --seed`, key id 1, checked against the pinned public key) the owner signs the same
  way without a build key.
- ESP. `Boot/image.sh --trustcache` puts the image at `\system\trustcache.img`;
  `Boot/run-xnu.sh --trustcache` passes it through.
- Loader (`Boot/loader/main.c`, x86_64). It reads the file (refused when empty or
  larger than TCHE's 131200-byte maximum), lays out an arena part after the RAM
  disk (`arena_layout`, `Boot/loader/placement.c`), writes
  `trust_cache_offsets_t {num_caches = 1, offsets[0] = 8}` and the image right after
  it, and publishes `/chosen/memory-map` `TrustCache` = `{u64 paddr, u64 length}`
  with `length = 8 + image size` exactly, because xnu hands module 0 everything to
  the end of the range and TCHE refuses trailing bytes. The arena is EfiLoaderData
  below `kaddr + ksize`, which xnu never gives back to the VM
  (`osfmk/i386/i386_vm_init.c:588-617`, loader.md §1); it is not freed with the
  device tree, so the cache stays mapped for the boot, as Image4 reads it in
  place. The loader does not judge the image: the kernel does.
- xnu: unchanged. With no `DeviceTree` entry the stock flattened lookup works
  (§2). An earlier version of this lane read the range from the `IODeviceTree`
  plane in an patchseries; it was dropped once the free was found to be the bug.
- Image4. `loadModule` validates the image against its key ring
  (`tc_validate_keys`) and prints `Image4: static trust cache loaded: ...`
  or `Image4: static trust cache refused: <reason>`; a refusal returns
  `kTCReturnError` and xnu panics (`failed to load static trust cache module: 0`).
  A MAC policy (`src/Image4Policy.c`, registered before `mac_policy_initmach`,
  boot stops if it fails) answers `mpo_vnode_check_signature`: a cdhash in a static
  cache is a platform binary, one in a loaded cache is accepted, one in no cache is
  refused (`EPERM`). Its `mpo_cred_label_update_execve` then looks up the loaded
  image's blob (`csvnode_get_blob`) and fails the exec when there is none (unsigned,
  or refused above) or its cdhash is in no trust cache, printing
  `Image4: exec of <name> refused: ...`.

## 5. Evidence

See ADR-165 and the lane's report for the quoted serial lines. The boot smokes:
`Tests/boot/smoke-xnu.sh` (the cache loads through the stock lookup, T0's cdhash
is found in it, T0 exits 42) and `Tests/boot/smoke-xnu-trustcache.sh` (a cache
with one entry byte changed is refused and xnu panics; a T0 signed outside the
cache and an unsigned T0 are refused at exec and never run).

## 6. Left open

- The exec check covers the main image only. Pages are not validated at fault
  time (no process enforcement), dylibs and `mmap`ed code are not checked, and
  entitlements are not read; that is AMFI's job and stays S12 work.
- arm64: the loader publishes no `TrustCache` there yet; §2 says where it must go.
- `tcsign`'s signer is the host-only RFC 8032 code of the host suite, not hardened
  against timing; it signs with a key that lives for one process.
