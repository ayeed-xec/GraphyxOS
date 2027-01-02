<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System: the names and versions that software looks up

What macOS answers when software asks which system, kext or library it has before it. ADR-840
says that GRAPHYX answers the same; this file holds the values and where each is from. The
kernel build (`Kernel/make.sh`), the kext property lists (`Kernel/Extensions/*/Info.plist`),
the manifests (`Manifests/*/manifest.toml`) and `forge sdk` implement it, and
`Tools/ci/check-kext-ids.sh` and the host suite `manifest_versions` hold them to it.

## Sources

| Id | Source |
|---|---|
| O1 | probe runs, macOS 26.3 (25D125), Mac15,6, `Tests/probes/results/*-Mac15,6-25D125-*.txt` |
| O2 | probe runs, macOS 26.6.2 (25G83), Mac16,12, `Tests/probes/results/*-Mac16,12-25G83-*.txt` |
| O3 | the 26.5 SDK (25F70) and macOS 26.6.2 (25G83), Mac16,12, `Tests/probes/results/20270102T053538Z-Mac16,12-25G83-disk.txt` |
| O4 | macOS 26.6.2 (25G83), Mac16,12, `Tests/probes/results/20270102T054741Z-Mac16,12-25G83-disk.txt` |
| A1 | Apple's xnu-12377.121.6, `Kernel/xnu` (`libsa/bootstrap.cpp`, `libkern/OSKextVersion.c`, `config/version.c.template`) |
| A2 | Apple's libpthread, `Libraries/libpthread/xcodescripts/kext.xcconfig` |

## Behavior

1. `uname -r` and `kern.osrelease` are `25.3.0` on macOS 26.3 and `25.6.0` on 26.6.2 (the
   `uname:` line of every file of O1 and O2). On 26.5 they are `25.5.0`: `pending-probe`, the
   `uname:` line of any results file from 26.5.
2. The kernel's version string is `Darwin Kernel Version <release>: <date>;
   root:xnu-<source version>~<build>/<config>` (O1: `root:xnu-12377.81.4~5/RELEASE_ARM64_T6030`;
   the format is in A1).
3. A kext version has at most four digits before the first dot (A1, `VERS_MAJOR_DIGITS`), so
   the version of the kernel's `com.apple.kpi.*` sets is the Darwin release, not the source
   version.
4. The kernel starts, before IOKit matches drivers, every kext whose identifier begins with
   `com.apple.kec.` and that has `AppleKernelExternalComponent` (A1, `libsa/bootstrap.cpp`).
5. The kernel side of libpthread is `com.apple.kec.pthread` (A2, `MODULE_NAME`).
6. The NVMe family is `com.apple.iokit.IONVMeFamily` (O1, `found ... bundle=`).
7. The APFS kext is `com.apple.filesystems.apfs` and the tmpfs kext `com.apple.filesystems.tmpfs`
   (O4, `kernel/kexts:kext`).
8. The ACPI platform kext is `com.apple.driver.AppleACPIPlatform`. AppleACPIEC and AppleACPIButtons
   name it as a library (O4, `kernel/kexts:needs`), so its identifier promises its classes. Our
   ACPIPlatform does not have them and keeps an identifier of ours. No kext of macOS 26.6.2 has
   `82574` or `8254` in its identifier (O4), so that driver does too.
9. `com.apple.security.AppleImage4` and `com.apple.driver.AppleMobileFileIntegrity` have
   `AppleSecurityExtension` (O4, `security-extension=yes`). The kernel loads the kexts that have it
   when the MAC framework starts, if the identifier begins with `com.apple.` (A1,
   `KLDBootstrap::loadSecurityExtensions`, `security/mac_base.c`). They are two kexts on macOS 26;
   macOS 27 adds `com.apple.security.Image4`.
10. `CFBundleVersion` and `OSBundleCompatibleVersion`: pthread `1` and `1.0`, IONVMeFamily `2.1.0`
    and `1.2.0`, tmpfs `1` and none. These are the same on 26.6.2 (O4) and 27.3.1, so they are taken
    for 26.5. The version of apfs changes with the release (`2811.160.7` on 26.6.2): its value on
    26.5 is `pending-probe`, `kernel/kexts:kext`, and ours stays `1.0.0`.
11. Current and compatibility versions of the dynamic libraries are those of the text stubs in
    the 26.5 SDK (O3, `sdk/tbd:library`). A version that a stub does not state is `1.0.0`. Of
    the libraries in the probe's list each one of ours has the SDK's values in its manifest, and
    `Tests/host/manifest_versions` holds them to it. A library outside that list has what a Mac
    showed: SkyLight is `600.0.0` and `64.0.0` on 26.3 and on 26.6.2.
12. CoreFoundation and Foundation are `5026.5.4` and libc++ is `2100.43.0` (O3). A Mac with 26.3
    has `4302.0.0` and `2000.67.0`, one with 26.6.2 `5026.6.7` and `2100.43.0` (O1, O2).

13. Telling GRAPHYX from macOS: the builder in the version string (`kern.version`,
    `uname -v`) is `GRAPHYX` where macOS has `root` (claim 2). There is no other key: a program
    looks for `; GRAPHYX:` in that string. `Tests/images/userland/kernel-version.c` holds it.
14. `hw.machine`, which `uname -m` prints, is `arm64` on arm64 (A1, `bsd/kern/kern_mib.c`) and
    `x86_64` on an Intel Mac. The x86_64 value is common public knowledge, not a probe result:
    no Intel Mac is at hand. On x86_64 the kernel asks the platform expert for it, so
    ACPIPlatform answers; the same test holds it. `hw.model` is a product name of Apple's and
    stays unanswered on x86_64.
15. `/System/Library/CoreServices/SystemVersion.plist` has the strings `ProductName`,
    `ProductVersion`, `ProductUserVisibleVersion` and `ProductBuildVersion`; CoreFoundation
    (`CFUtilities.c`) and programs read them there. On macOS 26.5 they are `macOS`, `26.5`,
    `26.5` and `25F71`. The build is the one of Apple's release page
    (<https://developer.apple.com/news/releases/release-20260511c/>). The other
    values have the form that 26.6.2 shows (O3, `system/version:file`), which also has
    `iOSSupportVersion`, `26.6`: the major and minor of `ProductVersion`. So it is `26.5` here,
    which is inferred and not measured on 26.5.
16. launchd sets the version sysctls at start (A1, `bsd/kern/kern_sysctl.c`). The kernel
    takes each from process 1 only, and once, except `kern.osversion`, which root may write: `kern.osproductversion` is `ProductVersion`, `kern.osversion` the
    build, `kern.osreleasetype` is `ReleaseType`, `kern.iossupportversion` is
    `iOSSupportVersion`, and `kern.osproductversioncompat` is `ProductVersion` of
    `SystemVersionCompat.plist`. A system for customers has no `ReleaseType`
    (`Libraries/Libc/libdarwin/variant.c`; O3), and its `kern.osreleasetype` is `User` (O3).
17. A macOS program linked against an SDK older than macOS 11, or run with
    `SYSTEM_VERSION_COMPAT=1`, gets `SystemVersionCompat.plist` when it opens
    `SystemVersion.plist`, and `kern.osproductversioncompat` for `kern.osproductversion`
    (`Libraries/libSystem/init.c`, A1 `libsyscall/wrappers/system-version-compat.c`). Without
    the file and with an empty sysctl it gets the real version. That is the case on 26.6.2, where
    the file does not exist (O3, `system/version:compat-file`), and here.

## State and formats

`Tools/ci/mac-kext-ids.txt` explains its fields.

## Tests

`Tools/ci/check-kext-ids.sh` (with its planted defects in `Tests/gates/planted.sh`),
`Tests/host/manifest_versions`,
`Tests/images/userland/kernel-version.c`, `system-version.c` and `version-file.c` in
`Tests/boot/smoke-userland.sh`, and the version
patterns of `Tests/boot/smoke-xnu.sh`, `smoke-xnu-arm64.sh` and `smoke-acpiplatform.sh`.

## Open points

Claim 1 and the version of apfs in claim 10: they need a Mac with 26.5.
