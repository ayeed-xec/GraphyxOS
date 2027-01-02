<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The verified boot chain

Status: **proposed**. Nothing in this document is built yet. The decisions are ADR-810
to ADR-818 in [DECISIONS.md](../DECISIONS.md).

Sources: the UEFI 2.10 specification, RFC 8032 (Ed25519), FIPS 180-4 (SHA-384), NIST
SP 800-57 (one key, one purpose), Apple's published *Apple Platform Security* guide for
the shape of the chain, and Apple's open-source xnu for every property the kernel reads.
No other material was used.

## 1. What the chain guarantees

When the loader hands control to a kernel:

1. The kernel collection, the static trust cache, the RAM disk and the boot command
   line are exactly the bytes that one signed manifest names. Not one byte of them was
   parsed before it was proved.
2. The manifest was signed by a key the loader was built with.
3. The manifest is not older than the newest one this machine has accepted.
4. Debugging, relaxed system integrity protection and a fixed kernel address are on
   only when the signed manifest says so, never because of text on the boot volume or
   in the firmware's load options.
5. The kernel runs at an address chosen at random for this boot.
6. The kernel can read what was verified, under which key and with which policy.

When any of this cannot be shown, the loader does not start a kernel. It says why on
the serial line and on the screen and returns to the firmware. There is no second,
unverified way to load a kernel.

### What it does not guarantee

- The loader itself is proved by the firmware (UEFI Secure Boot), not by us. With
  Secure Boot off, nothing proves the loader, and the loader says so (section 9).
- The root volume on disk is not covered. Only a RAM disk is. A sealed root volume is
  the APFS work's (`Docs/design/apfs/security.md`).
- No production key exists. Every key in the tree and in CI is a **test key**, and the
  loader shows that (section 4).

### Known gaps in the start order

- arm64, `VirtBoardPlatform`: the devices are published beside the interrupt
  controller, not after it. Message interrupts are safe, because `IOPCIFamily` waits for
  the `GICv3` service, which registers once it is attached to the platform's interrupt
  controller. `GICv3` gives out its name (`registerInterruptController`) a few steps
  before that, so a device with an interrupt line, whose driver finds it by name and
  raises an interrupt within those steps, would come before the handler. Read from the
  source, not seen in a run. On x86_64 `ACPIPlatform` publishes no device before the
  boot processor takes interrupts.

## 2. The chain

| Step | Who checks | What is checked | With what |
|---|---|---|---|
| 1 | firmware | the loader image | UEFI Secure Boot (`db`), when on |
| 2 | loader | `\system\boot.manifest` | Ed25519 key built into the loader |
| 3 | loader | epoch of the manifest | the machine's stored epoch and the loader's own floor |
| 4 | loader | kernel collection, trust cache, RAM disk | SHA-384 digests in the manifest |
| 5 | loader | command line and policy | the manifest's own fields |
| 6 | kernel (Image4) | signature of the trust cache | as today (ADR-165); now a second check |

## 3. The manifest

One file, `\system\boot.manifest`, at most 4096 bytes, little-endian, fixed layout.

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | magic | `BOOTMNFT` |
| 8 | 4 | version | 1 |
| 12 | 4 | total size | equals the file's size |
| 16 | 4 | key id | 1 production, 2 per-build |
| 20 | 4 | architecture | the Mach-O CPU type the loader was built for |
| 24 | 8 | epoch | section 6 |
| 32 | 8 | policy | section 5 |
| 40 | 16 | build id | given by the build, else the first 16 bytes of the kernel's digest |
| 56 | 4 | object count | 1 to 3 |
| 60 | 4 | command line length | 0 to 1023 |
| 64 | 64 each | objects | tag (4), flags (4, zero), size (8), SHA-384 (48) |
| … | length | command line | printable ASCII, no NUL |
| end − 64 | 64 | signature | Ed25519 (RFC 8032, pure) over every byte before it |

Objects have fixed names. The manifest holds no path.

| Tag | File | Limit | Needed |
|---|---|---|---|
| `krnl` | `\system\kernelcache` | 256 MiB | always |
| `trst` | `\system\trustcache.img` | 131200 bytes | when the kernel is xnu |
| `rdsk` | `\system\ramdisk.dmg` | 4 GiB − 1 | optional |

A tag appears at most once, in this order. A file whose tag is not in the manifest is
not opened. The five kernel paths and two RAM disk paths the loader tries today become
one each; the test kernels and `Boot/run-xnu*.sh` move to `\system\kernelcache`.

### Why this shape

- **Fixed layout, no DER.** The loader reads four fields (magic, version, size, key id)
  before the signature is checked, and each is compared with a constant or with the
  file size. Everything else is read after the signature holds. Apple's Image4 is DER;
  a DER reader in front of the signature check is code that runs on unproved bytes.
- **The command line is in the manifest, not in a hashed `boot.cfg`.** One file fewer
  to read, and the line cannot be swapped between the check and the use. `\boot.cfg`
  and the firmware's load options remain, for developer mode only (section 5).
- **Sizes are signed.** The loader compares the file's size before it reads, so it
  never allocates or reads more than the signer meant.
- **The architecture is signed**, so a manifest for one machine type is not accepted
  on another.
- **The magic is part of the signed bytes.** A trust cache begins with `TCHE`, so a
  signature made for one format can never be valid for the other, even if someone
  used one key for both against the rule in section 4.

### Order in the loader

1. Read the manifest. Refuse a size above 4096 or below the smallest valid one.
2. Compare magic, version, total size. Find the key for the key id.
3. Verify the signature (`cced25519_verify_strict`).
4. Now parse: architecture, counts, tags, order, sizes, command line characters.
5. Check key and policy (section 5), then the epoch (section 6).
6. For each object: open, compare the size, read once, SHA-384 the bytes in memory,
   compare in constant time. The bytes that were hashed are the bytes used.
7. Only now parse the kernel (`parse_any`) and the rest.

The RAM disk is large, so it is read straight into its final place and hashed there.
On a mismatch that memory is cleared and the boot stops; nothing has used it.

### Messages

Every refusal is one line, on serial and on the firmware's console:
`LOADER ERR trust <object> <reason>`, where object is `manifest`, `kernel`,
`trust-cache`, `ramdisk`, `command-line`, `policy` or `epoch`, and reason is one of
`missing`, `size`, `format`, `key`, `signature`, `digest`, `architecture`, `old`,
`not-allowed`, `store`. The loader then returns `EFI_SECURITY_VIOLATION`.

A good chain prints `LOADER trust ok key=<id> epoch=<n> policy=<hex> build=<uuid>`.

## 4. Keys

| Key id | Name | Where the public half comes from | May sign |
|---|---|---|---|
| 1 | production | a header given to the loader's build; **none exists** | manifests without any developer bit |
| 2 | per-build | generated by the build, as the trust cache's is (ADR-165) | any manifest |

- A loader is built with key 1, key 2, or both. A slot without a key accepts nothing.
- Boot keys sign boot manifests only. They are not the trust cache keys, although the
  same build step makes the per-build pair of each.
- The per-build seed lives in that build's own directory, because one build signs many
  test images at different times. It is never in the tree and never leaves the build.
  Whoever holds it can sign only for the loader of that one build.
- The tree holds no private key. Tests that need a "production" manifest generate a
  key in the test and build a loader with it; the loader then reports `test-keys=1`
  because the key did not come from a release build.
- A loader that has key 2 built in is a development loader. Under Secure Boot it runs
  only where the owner enrolled the key that signed it.

`Boot/mkmanifest` (new, ours) hashes the files, writes the manifest and signs it. It is
run last in a build, because the collection embeds the trust cache's key and so exists
only after the cache is signed.

## 5. Policy

The policy word is the only source of relaxed security state.

| Bit | Name | Effect |
|---|---|---|
| 0 | developer | developer mode (below); needed by every other bit |
| 1 | operator arguments | the load options or `\boot.cfg` are added after the signed line |
| 2 | kernel debug | debugger arguments pass; arm64 gets `/chosen/debug-enabled` |
| 3 | fixed address | no KASLR slide |
| 4 | unsealed root | arm64 `lp-sip1`; x86_64 `CSR_ALLOW_UNAUTHENTICATED_ROOT` |
| 5 | integrity mask | bits 32-63 are the CSR mask: arm64 `lp-sip0`, x86_64 `csrActiveConfig` with `kBootArgsFlagCSRActiveConfig` |
| 6-31 | reserved | must be zero |

Rules:

- A manifest signed by key 1 with any policy bit set is refused. A production chain
  cannot be in developer mode.
- Without bit 0 the kernel gets the signed line and nothing else, and every word of
  that line must be in the allow list (`-v`, `-noprogress`, `rd=md0`, `cpus=`,
  `maxmem=`; the list is one table shared by the loader and `mkmanifest`, which
  refuses to sign a line the loader would refuse). Load options and `\boot.cfg` are
  ignored, and the loader says that it ignored them.
- Operator text (bit 1) is taken from the load options only when every unit is
  printable ASCII up to a NUL and the size is even; a leading image name, as the UEFI
  shell passes it, is dropped. Anything else is not a command line and is ignored with
  a message. A line that does not fit is refused, never cut (BOOT-4).
- The loader no longer has a built-in command line. Today's
  `bootline w1-harness debug=0x14e` goes; the harness puts its line in the manifest.
- `authenticated-root=0` and `debug=` on the command line stop deciding anything in
  the loader. The loader derives the device tree and `boot_args` from the policy.

### Developer mode

Developer mode is bit 0 in a manifest signed by a per-build key. It is the mode of
every CI image, because the tests need the debugger and the serial console.

It is visible in three places:

- serial: `LOADER developer-mode policy=<hex>`;
- screen: a line on the firmware's console before the kernel starts, and the kernel
  can show it later from the device tree;
- device tree: `/chosen/boot-policy/developer` = 1.

## 6. Anti-replay: the epoch

The epoch is a 64-bit number in the manifest. It rises when a build fixes something
that must not come back, not with every build.

The loader accepts a manifest when
`epoch >= max(floor built into the loader, epoch stored on the machine)`.

- **Stored epoch.** A UEFI variable under our vendor GUID, non-volatile, with
  boot-services access only (no runtime access). After `ExitBootServices` nothing can
  read or write it, so a running system cannot lower it. Under Secure Boot only code
  the firmware accepted runs before that point.
- **Floor.** A constant in the loader. A new loader refuses old manifests even on a
  machine whose variable store was reset.
- Only a chain signed by key 1 raises the variable, after all checks pass and before
  `ExitBootServices`. A per-build or developer chain never writes it, so a test image
  cannot lock a machine against a production image.
- Under key 1, a variable that cannot be read (other than "not found") or written
  refuses the boot (`epoch store`). Under key 2 a variable that cannot be read is
  ignored, with a message; the loader's floor still holds.
- The epoch is not a machine identity. Apple binds a manifest to one device with a
  nonce from the Secure Enclave; we have no such component, and say so.

### The trust cache shares it (CRYP-2)

The static trust cache is in the manifest by digest, so an old cache can only come
with its old manifest, and the epoch refuses that. This needs no change to the cache.

The epoch has one source: `Boot/include/boot_epoch.h`, a header with one number
(`BOOT_EPOCH`), read by the loader's build (the floor), by `mkmanifest`, by the trust
cache signer and by the Image4 build.

For every cache, static or loaded later, the contract with the code signing work
(`wp/codesign-enforcement`, which owns `Kernel/Extensions/Image4`) is:

- TCHE version 2 carries the epoch as a signed 64-bit little-endian number at offset
  44, in bytes that version 1 keeps zero. Version 1 means epoch 0.
- Image4 refuses a cache whose epoch is below the larger of its own compiled-in epoch
  and `/chosen/boot-policy/epoch` (section 8), for key 1 and key 2 alike.
- A cache signed once by a production key is then valid only until the epoch rises.

## 7. Cryptography in the loader

- One source: `Kernel/libcc_kext`. The loader's build compiles `src/ecc/ed25519.c`,
  `ed25519_field.c`, `src/digest/sha2.c`, `ccdigest.c`, `src/misc/cc_misc.c`,
  `src/cpu/probe.c` and the SHA-512 accelerator units, freestanding. No second copy of
  Ed25519 or SHA-2 enters the tree. Checked on 2027-01-01: these units compile with the
  loader's flags for x86_64 and arm64; the arm64 accelerator unit needs
  `-mno-implicit-float` in place of `-mgeneral-regs-only`, as in the kernel's build.
- Verification only. The loader holds no private key and links no signing entry.
- Unlike the kernel (ADR-680), the loader owns the vector registers: the UEFI calling
  convention allows their use. So the loader lets the library's CPU probe pick the
  ARMv8.2 SHA-512 instructions or the AVX2 path.
- Digest compare is `cc_cmp_safe`.

### Speed

Measured here with the same source on the host (Xeon 2.3 GHz, 256 MiB, one run):
SHA-384 at 736 MiB/s with AVX2, 485 MiB/s scalar. A 40 MiB collection with a 128 MiB
RAM disk costs about 0.25 s with AVX2. One Ed25519 verify is well under 1 ms.

The loader prints `LOADER time read-us= hash-us= verify-us= total-us= slide-us=` from the TSC or
the arm64 counter.

Measured on 2027-01-01 with the x86_64 xnu kernel of this tree (17.9 MB, no RAM disk)
under QEMU without hardware virtualisation, three boots: reading the file 70 to 73 ms,
SHA-384 99 to 102 ms, the signature 8.6 to 8.9 ms. The loader before this design read
the same file and did the other two not at all, so the chain adds about 110 ms in that
emulator. The emulator runs the hash at about 170 MiB/s, against 736 MiB/s on the host
itself, so on hardware the same kernel costs about 25 ms. Not verified: a measurement
on hardware, on arm64, or with a RAM disk and a collection of kexts.

## 8. What the kernel is told

| Where | Property | Value | Reader |
|---|---|---|---|
| `/chosen` | `boot-manifest-hash` | SHA-384 of the whole manifest, 48 bytes | xnu `IOGetBootManifestHash` (`iokit/bsddev/IOKitBSDInit.cpp`) |
| `/chosen/boot-policy` | `epoch` | 64-bit | Image4 (requested) |
| | `policy` | 64-bit | anyone |
| | `key-id`, `build-id` | 32-bit, 16 bytes | anyone |
| | `developer`, `test-keys`, `secure-boot` | 32-bit, 0 or 1 | anyone |
| `/chosen/asmb` (arm64) | `lp-sip0`, `lp-sip1` | from policy bits 5 and 4 | xnu `bsd/kern/kern_csr.c` |
| `/chosen` (arm64) | `debug-enabled` | only with policy bit 2 | xnu `pexpert/arm/pe_init.c` |
| `boot_args` (x86_64) | `flags`, `csrActiveConfig` | from policy bits 5 and 4 | xnu `bsd/kern/kern_csr.c` |

Probe request R270 (to be written with the stage): the names and sizes of the
properties under `/chosen` and `/chosen/asmb` on a Mac, read with IOKit, to confirm the
sizes xnu's source implies.

## 9. UEFI Secure Boot

- The loader image is made signable: page-aligned sections, no section both writable
  and executable, the NX-compatible flag, a valid checksum. Signing is Authenticode
  with the owner's key; the tree holds no such key.
- The loader reads the firmware's `SecureBoot` variable and reports it
  (`LOADER secure-boot=0|1`, `/chosen/boot-policy/secure-boot`). With 0 the chain
  starts at the loader's own keys and nothing vouches for the loader.
- A test boots OVMF with enrolled test keys: a signed loader starts, an altered one
  is refused by the firmware.
- Later, its own ADR: measuring the manifest into a TPM (TCG2 protocol).

## 10. KASLR

Today the collection has no fixups (ADR-85) and its bytes are final for slide 0, so no
slide is possible. The design:

1. `Tools/kernelcache` writes `LC_DYLD_CHAINED_FIXUPS` for the collection, the form
   xnu's `kernel_collection_slide` reads. The manifest covers the file as written.
2. **arm64**: the loader picks a slide, sets `virtBase` and loads the collection;
   xnu rebases itself (`arm_slide_rebase_and_sign_image`, `osfmk/arm/arm_init.c`).
3. **x86_64**: physical and virtual address move together
   (`PA = VA − 0xffffff8000000000`). The loader picks a slide in 2 MiB steps among the
   ranges the memory map leaves free, rebases the kernel proper, sets `kslide`; xnu
   rebases the kexts (`i386_slide_and_rebase_image`, `osfmk/i386/i386_init.c`). This
   also ends today's refusal when the firmware keeps memory in the one fixed range.
4. The slide comes from the same random sources as the kernel's seed. No source, no
   boot, as today for the seed.
5. Slide 0 is chosen only with policy bit 3.

What xnu's source fixes for the x86_64 form (read for stage 5):

- The kernel proper is rebased by the loader, from the kernel's own local relocation
  records (`LC_DYSYMTAB`, `nlocrel`; 66118 of them in today's kernel). xnu says so
  where it rebases the rest (`i386_slide_and_rebase_image`: the booter has already
  rebased the kernel) and later hides those records (`i386_vm_init.c`).
- xnu finds the slide itself: the address of its own header minus the first
  segment's `vmaddr`. It then walks the collection's chains and adds the slide to
  the addresses in every member's load commands.
- A chained pointer holds an offset of 30 bits from a base, and the base of the
  boot collection is its lowest top-level segment plus the slide
  (`PE_set_kc_header`, `pexpert/gen/kcformat.c`). Our collection header lies above
  the kernel (ADR-86) and today lists only its own four segments, so the tool adds
  the kernel's lowest segment, `__HIB`, to the collection's top-level segments:
  the base is then the start of the kernel and every address in the collection is
  an offset above it.
- `DYLD_CHAINED_PTR_X86_64_KERNEL_CACHE`: the next pointer is up to 4095 bytes on, in
  steps of one byte; one chain start for each 4 KiB page, relative to the collection
  header. A page with more than one start is not implemented in xnu
  (`osfmk/mach/dyld_kernel_fixups.h`), and the tool never writes one.

So on x86_64 the tool writes chains for the kexts' pointers only and keeps the
kernel's relocation records; on arm64, where xnu rebases itself, it writes chains for
every pointer.

What the stage fixed for x86_64 (ADR-820, `Boot/loader/slide.c`, `Docs/BootArgs.md`
"The slide"):

- 1 to 255 steps of 2 MiB, so 255 places at most: the kernel's text stays on the
  2 MiB boundary its page tables are built for. A step is a choice when the kernel,
  the arena and the pages xnu takes above them for its first page tables are memory
  the kernel may have, and end inside the first 1000 MiB, which is all that xnu's
  first page tables can describe (`Idle_PTs_init`, `NKPT`).
- The random bits are a draw of their own from the sources of the seed, so the seed,
  which the kernel keeps, does not tell the slide.
- Every relocation record is checked before anything is moved: a plain local address
  of 4 or 8 bytes, in bytes the file provides, holding an address of the image. The
  manifest has already proved the file; the check keeps the loader's own writes
  inside the image whatever a signed file holds.
- `kmod_info.address` is the one address of a kext that is not chained: xnu adds the
  slide to it by hand when it reads the prelink info.
- A kernel that cannot be moved starts only with policy bit 3.
- Without developer mode the loader prints how many places there were and no address.
  The loader's copy of the random bits is cleared as soon as the place is chosen.

Cost, measured on 2027-01-02 under QEMU TCG, x86_64, four boots: checking the
kernel's 66118 records and adding the slide takes 3.5 to 3.9 ms together
(`slide-us=` of `LOADER time`), against about 215 ms for reading and proving the
files. Not measured: hardware.

What the bound means for a system image: on x86_64 the kernel collection, the RAM
disk and the trust cache together must end inside the first 1000 MiB
(`Docs/BootArgs.md`, "The slide"). The integrated system image therefore has its
root on a disk; a RAM disk is for small test roots only.

What the stage fixed for arm64 (ADR-821):

- The tool writes every address of the collection as a chain
  (`DYLD_CHAINED_PTR_64_KERNEL_CACHE`: 30 bits from the collection's header, the
  next place up to 4095 steps of 4 bytes on, one start for each 16 KiB page), the
  kernel's as well as the kexts'; `kmod_info.address` stays plain as on x86_64. xnu
  walks them before it uses any address (`arm_slide_rebase_and_sign_image`).
- The slide is virtual only: the loader adds 1 to 255 steps of 32 MiB to
  `virtBase`. 32 MiB is the block xnu's first mapping is built of, so an address
  keeps its offset inside a block; 255 steps keep the kernel inside the first
  64 GiB of the kernel's address space, which one first-level table entry covers and
  below which its heap does not begin.
- Every step is a choice: nothing physical moves, so the memory map does not enter.
  The cost in the loader is one random draw; xnu's walk of the chains replaces the
  plain addresses it read before.
- A collection without chains starts only with policy bit 3.

Tests: the loader's arithmetic on the host (`Tests/boot/handoff-units.sh`); under
QEMU, for x86_64 and arm64, the kernel reports a slide that is not zero, boots
differ, a developer manifest with bit 3 gives slide 0
(`Tests/boot/smoke-xnu-slide.sh`), and a kernel that cannot be moved is refused
without that bit (`Tests/boot/smoke-trust.sh`).

## 11. Code layout

| Path | Content |
|---|---|
| `Boot/loader/manifest.c`, `.h` | envelope check, signature, parse, digest compare; no firmware calls, so the host tests run it as it is |
| `Boot/loader/policy.c`, `.h` | policy rules, the command line allow list, what goes to the device tree |
| `Boot/loader/epoch.c`, `.h` | the stored epoch |
| `Boot/mkmanifest/` | host tool: hash, write, sign |
| `Boot/image.sh` | writes and signs a manifest for every image it makes |
| `Tests/host/boot_manifest/` | vectors, ASan/UBSan, a fuzzer, every signature and digest byte flipped |
| `Tests/boot/smoke-trust*.sh` | the boot tests of section 12 |
| `Tests/boot/smoke-xnu-strict.sh` | xnu and T0 under policy 0, read from the screen; the other xnu boot tests sign with developer mode and the kernel debugger (0x5, or 0x15 for a root that is not sealed) because they read the serial console |
| `Boot/loader/slide.c`, `.h` | the slide: the choice among the free places, the check of the kernel's relocation records, the move; no firmware calls |
| `Tools/kernelcache/src/chain.rs` | the collection's chained fixups: written for the kexts, and walked as xnu walks them by the checker |
| `Tests/boot/smoke-xnu-slide.sh` | xnu reports a slide that is not zero, boots differ, a fixed-address policy gives slide 0 |

## 12. Stages

Each stage starts with a test that fails.

| Stage | Content | Tests |
|---|---|---|
| 1 | manifest code and `mkmanifest` | host: vectors from RFC 8032 and FIPS 180-4, each flipped byte refused, truncation, counts, order, fuzzer |
| 2 | loader verifies; `image.sh` signs; one path per object | boot, both architectures: good chain boots; altered manifest, kernel, trust cache, RAM disk each refused with its message; missing manifest refused |
| 3 | policy and command line; built-in line removed; `Docs/BootArgs.md` rewritten | boot: production-style manifest ignores `\boot.cfg`; developer mode is shown in all three places; key 1 with a developer bit is refused |
| 4 | epoch; device tree properties; probe R270 | boot: old epoch refused after a newer one booted; loader floor refuses |
| 5 | KASLR: collection fixups, x86_64, arm64 | section 10 |
| 6 | Secure Boot image rules and the OVMF test | section 9 |

Boot time is measured at stage 2 (cost of verifying) and stage 5 (cost of rebasing).

## 13. Audit findings

| Finding | Answer |
|---|---|
| BOOT-1 | sections 3 to 5 |
| BOOT-2 | section 10 |
| BOOT-3 | section 5: no built-in line, debug only by policy |
| CRYP-2 | section 6 |
| BOOT-4 | section 5, operator text |
| BOOT-5 | section 14, stage 2 |
| BOOT-8 | section 14, stages 2 and 6 |
| BOOT-9 | section 14, stage 2 |
| BOOT-10 | section 14, stage 5 |
| PATCH-1 | ADR-819, separate from the chain |

## 14. Loader and tool corrections that travel with the stages

These are not part of the chain, but the stages touch the same code.

- **Runtime window and a large RAM disk (BOOT-5), stage 2.** One helper answers "which
  physical page does xnu's early static map show for this address", and both places
  that need it use it. The runtime window moves before the RAM disk in the arena, and
  a RAM disk the hand-off cannot describe is refused before `ExitBootServices`, with
  the size in the message.
- **The seed after the hand-off (BOOT-9), stage 2.** Once the device tree is built,
  the loader clears its own copies of the random seed, and later of the slide.
- **Collection tool bounds (BOOT-10), stage 5.** `Tools/kernelcache` refuses a member
  segment whose memory size exceeds its file size by more than a stated bound, and
  names the segment.
- **riscv64 image (BOOT-8), stages 2 and 6.** The verifier's tables hold addresses, so
  from stage 2 `elf2pe` writes a base relocation table for a riscv64 image and
  refuses an absolute form the table cannot express. Stage 6 sets the NX-compatible
  flag for every architecture. Nothing else is done for riscv64.