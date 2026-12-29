<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Entitlements (ADR-381)

An entitlement is a key/value pair in the XML property list that a signed program carries in
slot -5 (`CSSLOT_ENTITLEMENTS`) of its code signature. It answers one question a driver can
ask about the calling process: does this program carry key K with value true (or string S, or
false)?

## Who grants

Only the signing authority. `forge codesign --entitlements <plist>` embeds the plist as a
`CS_GenericBlob` (`CSMAGIC_EMBEDDED_ENTITLEMENTS`) in slot -5, and the code directory covers
that slot's hash. `forge image` signs the programs listed in `[entitlements]` of its
`image.toml` from the named plist; for the userland test image, `/bin/en0` is signed from
`Tests/images/userland/en0/en0.plist`.

Nothing at runtime grants an entitlement. A program's uid, root, or
`kIOClientPrivilegeAdministrator` does not substitute for the blob.

## Who checks

The kernel only reads.

1. `csblob_get_entitlements` (`Kernel/xnu/bsd/kern/ubc_subr.c`) returns the slot -5 blob, and
   only if the code directory's hash for that slot matches the blob and the signature is
   valid. A missing slot, a hash the code directory does not cover, or a signature that did
   not verify is the same as no entitlement.
2. `grap_entitlement_copy` and `grap_entitlement_boolean`
   (`Kernel/Extensions/Image4/src/Entitlements.cpp`) read the blob through
   `csblob_get_entitlements` and look up the caller's fixed key over the bounded reader in
   `Kernel/Extensions/Image4/src/entitlements_xml.c`. Image4 exposes both through the AMFI
   `copyEntitlementAsOSObject` hooks, which `IOUserClient::copyClientEntitlement` calls.
3. The caller names the key. It is always a constant chosen by the driver, never a
   program-supplied string.

## Bounds on the blob

The blob is untrusted input even after the signature, so the reader allocates nothing and
denies on any error:

- blob over 16 KiB: denied;
- nesting over 16 levels, more than 256 keys or 1024 nodes: denied;
- text over 1024 bytes: denied;
- duplicate keys, entities, a DTD internal subset, trailing bytes, a wrong header length or
  a malformed document: denied;
- only `<true/>`, `<false/>` and `<string>` have a value; any other value type is denied.

## Users

`IONetworkStackUserClient::initWithTask` and `IONetworkStack::setProperties`
(`Kernel/Extensions/IONetworkingFamily/IONetworkStack.cpp`) both require
`com.apple.networking.ionetworkstack.user-client` to be true before a connection opens and
before the command that names an interface `en0` runs. `/bin/en0`
(`Tests/images/userland/en0.c`) carries that entitlement and drives the user client through
a client generated from xnu's `device.defs`.

## Tests

- `Tests/host/image4`: the parser against truncated, oversized, nested, duplicate-key,
  malformed and absent blobs, with ASan and UBSan fuzzing.
- `Tests/forge/codesign`: signing with and without `--entitlements`, slot -5 hashing and
  verification including a same-length wrong-hash blob.
- `Tests/boot/smoke-userland.sh`: `/bin/en0` runs on the userland image, opens the user
  client and finds `en0` in the interface list.
