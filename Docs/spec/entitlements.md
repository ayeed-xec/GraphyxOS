<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Entitlements (ADR-381)

An entitlement is a key/value pair in the XML property list that a signed program carries in
slot -5 (`CSSLOT_ENTITLEMENTS`) of its code signature. It answers one question a driver can
ask about the calling process: does this program carry key K with value true (or string S, or
false)?

The DER entitlements slot (7, `CSSLOT_DER_ENTITLEMENTS`) is not used: `forge` writes only
slot -5 from `--entitlements` / `[entitlements]`, and the kernel reader reads only slot -5.
A program that carried entitlements only in slot 7 would read as carrying none (every query
denied); no program in the image is signed that way today.

## Who grants

Only the signing authority. `forge codesign --entitlements <plist>` embeds the plist as a
`CS_GenericBlob` (`CSMAGIC_EMBEDDED_ENTITLEMENTS`) in slot -5, and the code directory covers
that slot's hash. Before signing, `forge` runs the same grammar and limits as the kernel
reader (`Tools/forge/src/entitlements.rs`) and refuses a plist the kernel would refuse.
`forge image` signs the programs listed in `[entitlements]` of its `image.toml` from the
named plist; for the userland test image, `/bin/en0` is signed from
`Tests/images/userland/en0/en0.plist`, and `/bin/en0-denied` is signed with no entitlements.

Nothing at runtime grants an entitlement. A program's uid, root, or
`kIOClientPrivilegeAdministrator` does not substitute for the blob.

## Who checks

The kernel only reads.

1. `csblob_get_entitlements` (`Kernel/xnu/bsd/kern/ubc_subr.c`) returns the slot -5 blob, and
   only if the code directory's hash for that slot matches the blob and the signature is
   valid. A missing slot, a hash the code directory does not cover, or a signature that did
   not verify is the same as no entitlement.
2. `Image4` reads the blob with an iocount held on the executable vnode. It takes the vnode
   with `proc_getexecutablevnode` and its offset with `proc_getexecutableoffset`, and denies
   when an `exec` replaced the vnode in between. `csvnode_get_blob` then finds the signature,
   and `vnode_put` drops the vnode after the parse
   (`Kernel/Extensions/Image4/src/Entitlements.cpp`), so another thread's `exec` or exit
   cannot free the blob while it is parsed. These are the functions xnu exports to kernel
   extensions for this.
3. `image4_entitlement_copy`, `image4_entitlement_boolean` and `image4_entitlement_string`
   (`Kernel/Extensions/Image4/src/Entitlements.cpp`) look up the caller's fixed key over the
   bounded reader in `Kernel/Extensions/Image4/src/entitlements_xml.c`
   (`entitlements_blob_parse`, `entitlements_lookup`, `entitlements_string_equals`). Image4
   exposes them through the AMFI `copyEntitlementAsOSObjectWithProc`,
   `queryEntitlementBooleanWithProc` and `queryEntitlementStringWithProc` hooks, which
   `IOUserClient::copyClientEntitlement` and the AMFI string/boolean queries call.
4. The caller names the key. It is always a constant chosen by the driver, never a
   program-supplied string.

## Bounds on the blob

The blob is untrusted input even after the signature, so the reader denies on any
error. Its one allocation is a fixed 3 KiB for the key table and the key in hand, which is
too much for a 16 KiB kernel stack; a failed allocation denies too:

- blob over 16 KiB (including the 8-byte header): denied;
- nesting over 16 levels, more than 256 keys or 1024 nodes: denied;
- text over 1024 bytes: denied;
- a wrong magic, a wrong header length, a DOCTYPE internal subset, an unknown entity, an
  unknown element, trailing bytes, or a malformed document: denied;
- duplicate keys in any dictionary: denied.

The reader accepts the value kinds plutil writes: `<dict>`, `<array>`, `<string>`,
`<integer>`, `<real>`, `<date>`, `<data>`, `<true/>`/`<true></true>` and
`<false/>`/`<false></false>`, self-closing `<array/>`, `<dict/>`, `<string/>` and `<data/>`,
attributes such as `<plist version="1.0">`, comments, and the five predefined entities plus
numeric character references (`&amp;`, `&#65;`, `&#x42;`). Entities are decoded; an unknown
or malformed reference denies the blob. Only booleans and strings have a value; every other
value kind is accepted and reported as `ENTITLEMENT_KIND_OTHER` without denying the file.
One such element does not deny the entitlements beside it.

Duplicate-key detection is a fixed 512-slot open-addressed hash table shared by all
dictionaries in the parse (scoped per dictionary), so it is linear in the number of keys.
The host suite prints its timing: on this Mac (host `-O2`) a 256-key dictionary parses in
9.7 us (it took 2.8 ms with the quadratic scan) and a typical two-key entitlements blob
parses in 0.32 us; with ASan and UBSan the same figures are 126 us and 2.8 us.

## Caching

The query deliberately does not cache its result with the signature blob. Each query
re-checks the blob hash (`csblob_get_entitlements`) and re-parses the XML; measured on the
host, that is 0.32 us of parsing plus 0.70 us for a SHA-512 of the typical blob (2.8 us and
10 us under ASan and UBSan) per query. A cache would have to live beside `cs_blob`, survive
`exec` replacing the vnode, be locked for concurrent queries, and reserve up to 16 KiB of
parsed data per process for a check that runs once per user-client open, not per packet.
The per-query cost is three orders of magnitude below the syscall it serves, so the cache
is not worth a second untrusted-data lifetime; the numbers are re-printed by
`Tests/host/image4`.

## Users

`IONetworkStackUserClient::initWithTask` and `IONetworkStack::setProperties`
(`Kernel/Extensions/IONetworkingFamily/IONetworkStack.cpp:1106` and `:963`) both require
`com.apple.networking.ionetworkstack.user-client` to be true before a connection opens and
before the command that names a network interface runs. `/bin/en0`
(`Tests/images/userland/en0.c`) carries that entitlement and drives the user client through
a client generated from xnu's `device.defs`; `/bin/en0-denied`
(`Tests/images/userland/en0-denied.c`) is the same request without the entitlement and must
be refused with `kIOReturnNotPrivileged` at open or at the command.

## Tests

- `Tests/host/image4`: the parser against truncated (including cuts whose header length
  matches the cut text, so the XML parser sees the truncation), oversized, nested,
  duplicate-key, malformed, valid-plist and absent blobs; string-query equality; the linear
  256-key timing check printed beside the measurement; ASan and UBSan fuzzing.
- `Tests/forge/codesign`: signing with and without `--entitlements`, slot -5 hashing and
  verification including a same-length wrong-hash blob, signing a plist with every valid
  value kind, and refusing a plist the kernel would refuse (duplicate key, unknown element,
  unknown entity, truncated, over 16 KiB).
- `Tests/boot/smoke-userland.sh` (boots with `--nic` on x86_64 and arm64): expects `/bin/en0`
  to name the interface `en0` and `/bin/en0-denied` to be refused, 19 programs. **The boot
  has not been proven yet**: the QEMU boot test has been written and wired into the image,
  but it has not been run to completion, so the boot path and the end-to-end refusal are
  unverified until a boot shows it.
