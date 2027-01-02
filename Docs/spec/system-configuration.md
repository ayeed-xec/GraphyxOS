<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System configuration: configd, SystemConfiguration.framework and the address of en0

This spec is the design of network settings on GRAPHYX: the framework programs link
(`SystemConfiguration.framework`), the daemon that holds the settings (`configd`), the program
parts that give `en0` an address, routes and DNS settings, and the `scutil` command. It says
what is built from Apple's published source, what is cut and why, what the published source
lacks, who may change a setting, and how each part is tested. The decisions are ADR-1140 to
ADR-1169 in [../DECISIONS.md](../DECISIONS.md).

The work is four steps, one pull request or more for each (ADR-1140):

| Step | Result | Branch |
|---|---|---|
| 0 | this design | `wp/system-configuration-0` |
| 1 | `SystemConfiguration.framework`: dynamic store, preferences, reachability | `wp/system-configuration-1` |
| 2 | `configd` as a launchd service: store, notifications, access checks | `wp/system-configuration-2` |
| 3 | an address for `en0` by DHCP, with routes and DNS settings | `wp/system-configuration-3` |
| 4 | `scutil`, and boot tests on both architectures | `wp/system-configuration-4` |

Built so far (step 1, first part): the framework with reachability alone, for both architectures,
and the headers component. Apple's files of the store and the preferences include
`SystemConfiguration/SCPreferences.h`, which includes `Security/Security.h`; they are built when
Security's headers are staged. Reachability in the booted system is **Not verified**.

Every statement about a file was checked against that
file on 2027-01-02; statements about behaviour at run time are marked **Not verified** until
the step that builds the part has run its tests.

## Sources

| Id | Source |
|---|---|
| S1 | `Services/configd`, Apple's configd at tag `configd-1405.120.5`, commit `f6245c30f907567887bd7b4e1639dc3f3edea4f7`, APSL-2.0 (`VENDORS`, `Manifests/configd/PROVENANCE`) |
| S2 | `Services/configd/configd.xcodeproj/project.pbxproj`: targets, their source lists, header visibility and linked libraries, read with a property-list reader written for this check |
| S3 | Apple's bootp at tag `bootp-534.120.2`, commit `25029796948a368f40ded4f5a47a7945c13c4621`, tree `8f2337e7d3562c2534fdedafc4c1d08b407a9e07`, `https://github.com/apple-oss-distributions/bootp`; not in the tree yet (ADR-1141) |
| S4 | `apple-oss-distributions/distribution-macOS`, tag `macos-265`, file `release.json`: names `configd-1405.120.5` and `bootp-534.120.2` as parts of macOS 26.5 |
| S5 | `Kernel/xnu` at `xnu-12377.121.6`: `bsd/sys/kern_event.h`, `bsd/sys/codesign.h`, `bsd/net/route.h`, `bsd/net/bpf.h` |
| S6 | `Docs/spec/network.md`, `Docs/spec/entitlements.md`, `Docs/spec/launchd.md`, `Docs/spec/libsystem_configuration.md` and the manifests under `Manifests/` |
| S7 | Probe results under `Tests/probes/results`: the image name `/System/Library/Frameworks/SystemConfiguration.framework/Versions/A/SystemConfiguration` as loaded on macOS 26.3 |
| D1 | Apple's public documentation of the SystemConfiguration framework, and the documentation comments of the public headers in S1 |
| D2 | RFC 2131, RFC 2132, RFC 3442, RFC 3927, RFC 4361, RFC 5227 (DHCP for IPv4, its options, classless routes, link-local addresses, client identifiers, address conflict detection); RFC 4861, RFC 4862, RFC 8415 (neighbor discovery, address autoconfiguration, DHCP for IPv6); RFC 1035 (names in DNS options) |

The RFCs are the source of expected values in tests. They are not a source of code: the DHCP
client is Apple's (ADR-1142).

## What Apple publishes

1. S1 holds the whole configd project: the framework (`SystemConfiguration.fproj`, 74 source
   files in the macOS target), the daemon (`configd.tproj`, 22 source files), six plug-ins
   under `Plugins`, `scutil.tproj`, `scselect.tproj`, the preferences helper
   (`SystemConfiguration.fproj/helper`), the DNS and network information libraries (`dnsinfo`,
   `nwi`, `config-agent-info`, `libSystemConfiguration`), and tests (`sctest`, `tests`). (S2)
2. The macOS framework target lists 64 headers: 15 public, 26 private, 23 for the project
   only. Of the files its build phases name, two are not in the tree:
   `pppcontroller_mach_defines.h` and `pppcontroller_types.h`, which belong to Apple's ppp
   project. No other macOS target names a file the tree lacks. (S2)
3. The framework's order file (`/usr/local/lib/OrderFiles/SystemConfiguration.order`) is read
   from the build machine and is not published. The build script makes an empty one when the
   file is absent, so nothing depends on it. (S2)
4. S1 has no export list and no link stub. The framework exports what its sources define
   without `__private_extern__` or `static`. (S1, S2)
5. The version of the framework's library is the project version: `DYLIB_CURRENT_VERSION` and
   `CURRENT_PROJECT_VERSION` are `$(RC_ProjectSourceVersion)`, which for this tag is
   `1405.120.5`; `DYLIB_COMPATIBILITY_VERSION` is `1`. The bundle's `CFBundleVersion` and
   `CFBundleShortVersionString` are `1.21`. (S2, `SystemConfiguration.fproj/Info.plist`)
6. The daemon's launchd job is published: label `com.apple.configd`, program
   `/usr/libexec/configd`, Mach services `com.apple.SystemConfiguration.configd` and
   `com.apple.SystemConfiguration.configd.watchdog`, `KeepAlive` true, `EnableTransactions`
   true, `Umask` 18, `POSIXSpawnType` `Interactive`. (`configd.tproj/com.apple.configd.plist`)
7. The daemon's entitlements on macOS are published: 18 keys, among them
   `com.apple.networking.ionetworkstack.user-client`, which `en0` needs
   (`Docs/spec/network.md`). (`configd.tproj/entitlements-macOS.plist`)
8. `configd` links six plug-ins into itself as static libraries and looks them up by bundle
   id in a table: IPMonitor, InterfaceNamer, KernelEventMonitor, LinkConfiguration,
   PreferencesMonitor and QoSMarking are in `plugins_builtin`. IPConfiguration is in the load
   order list but not in that table: it is a bundle of another project. (S2,
   `configd.tproj/plugin_support.c`)
9. The DHCP client that macOS uses is published. `IPConfiguration.bundle` is a target of S3,
   installed in `/System/Library/SystemConfiguration`, built from 30 sources in
   `IPConfiguration.bproj` and the static library `bootplib` (32 sources). It holds DHCP for
   IPv4, ARP, link-local and manual addresses, router advertisements and DHCP for IPv6. (S3)
10. Licences of S3, file by file: 201 of its C, header, Objective-C, MIG and shell files carry the
    APSL header with "Version 2.0"; 14 carry a BSD notice (all under `rtadvd`, which is not
    built); 6 carry none (`bootpdutil.tproj/main.c`, `bootplib/symbol_scope.h`,
    `ipconfiglib/symlink_libipconfig.sh` and three under `rtadvd`), and fall under the root `APPLE_LICENSE`, which is APSL 2.0. No file names the
    GNU licences. Every source of `IPConfiguration.bproj` and all of `bootplib` except
    `symbol_scope.h` carry the APSL 2.0 header. Two files of `bootplib` carry a notice of the
    University of California below it: `arp.c` the BSD licence with four clauses, `in_cksum.c`
    the copyright line alone. (S3)
11. The client half of `libsystem_configuration` has all four sources in S1:
    `libSystemConfiguration/libSystemConfiguration_client.c`, `dnsinfo/dnsinfo_copy.c`,
    `nwi/network_information.c` and `config-agent-info/config_agent_info.c`. ADR-145 recorded
    three of them as absent; they are present under directory names that differ from the
    project's group names (ADR-1149). (S1, S2)

## What the published source needs and does not have

A header below is named by a source we would build, and no tree in this repository has it.

| Header or library | Used by | Owner on macOS | What we do |
|---|---|---|---|
| `nw/private.h` (libnetwork) | `SCNetworkReachability.c` (215 uses of `nw_` names), `SCNetworkSignature.c`, `nat64-configuration.c` | Network.framework, closed | reachability is ours (ADR-1148); the other two files are cut |
| `ne_session.h`, `NEHelperClient.h`, `NetworkExtension/*.h`, `Network/Network_Private.h` | `SCNetworkConnection*.c`, `VPN*.c`, one call in `SCProxies.c`, `scutil.tproj/nc.c`, IPMonitor's agents (`*.m`), `qos-marking.m` | NetworkExtension, closed | cut (ADR-1146, ADR-1164, ADR-1166) |
| `ppp/*.h`, `pppcontroller_*.h` | `SCNetworkConnection.c`, `ip_plugin.c` | ppp project, published, not in the tree | cut with the connection API |
| `EAP8021X/EAPClientProperties.h` | `SCNetworkInterface.c`, two string constants | eap8021x project, published, not in the tree | the two constants the source already spells out for other platforms (ADR-1147) |
| `os/state_private.h` | `SCDOpen.c`, `session.c`, four servers | libsystem_trace, closed | ADR-1147 |
| `CoreFoundation/CFXPCBridge.h` | `SCNetworkConnection.c`, `IPMonitorControl.c`, `CategoryManager.c` | CoreFoundation, not in the pinned CoreFoundation | the three files are cut |
| `WatchdogClient`, `PrivacyAccounting`, `BASupport`, `ProtocolBuffer`, `CoreWiFi`, `DiskManagement`, `lockdown.h`, `SoftLinking` | `configd.m`, `session.c`, `ip_plugin.c`, `WiFiUtil.m`, `preboot.m`, `ifnamer.c` | closed | each use is behind a switch of Apple's or is cut with its file (ADR-1147) |
| `IO80211`, `MobileGestalt.h`, `SymptomReporter`, `CoreFoundation/CFUserNotificationPriv.h` | `wireless.c`, `dhcp.c`, `report_symptoms.c`, `ipconfigd.c` of S3 | closed | ADR-1162 |
| IOKit.framework (`IOKitLib`) | `SCNetworkInterface.c`, `ifnamer.c`, `LinkConfiguration.c`, S3 | `Frameworks/IOKitUser`, pinned, not built (`Manifests/IOKitUser`: no sources) | built by the IOKit work on `wp/iokit-*`; these files wait for it (ADR-1159) |
| Security.framework: `SecTask*`, `Authorization*` | `session.c`, `SCHelper_server.c`, `SCPOpen.c` | `Frameworks/Security`, pinned, not built; work of `wp/security-*` | ADR-1155, ADR-1156 |
| `libbsm` (`audit_token_to_euid`, `audit_token_to_pid`) | `session.c`; `SCHelper_server.c` includes the header | not in the tree: `Manifests/libsystem_darwin/include/bsm/libbsm.h` declares nothing, and no source here defines the functions | written here in step 2 (ADR-1147) |
| `notifyd`, the server behind `notify_post` and `notify_register_*` | `eventmon.c`, `ifnamer.c`, `ip_plugin.c`, `set-hostname.c`, `dnsinfo_server.c`, `network_information*.c`, `scprefs_observer.c`; `timer.c` of S3 | `Services/Libnotify`, pinned; the client library `libsystem_notify` is built, the daemon is not (`Manifests/Libnotify`: no sources) | launchd's step L6; step 3 waits for it (ADR-1157) |
| `xpc_connection_copy_entitlement_value` | `libSystemConfiguration_server.c`, which the DNS and network information servers share | `Libraries/libxpc`, which does not have it | added to libxpc before step 3 |
| `xpc_dictionary_get_audit_token` | `SecTask.c` of Security, in `SecTaskCreateWithXPCMessage` | `Libraries/libxpc`, which does not have it | added to libxpc before Security builds that file |

## What is built from Apple's source

| Product | Install path | From | Step |
|---|---|---|---|
| `SystemConfiguration` | `/System/Library/Frameworks/SystemConfiguration.framework/Versions/A/` | S1 `SystemConfiguration.fproj`, less the cut files | 1 |
| `libsystem_configuration.dylib` | `/usr/lib/system/` | S1, all four client sources (ADR-1149) | 1 |
| `configd` | `/usr/libexec/` | S1 `configd.tproj` and the plug-ins KernelEventMonitor, InterfaceNamer, LinkConfiguration, PreferencesMonitor, IPMonitor | 2, 3 |
| `com.apple.configd.plist` | `/System/Library/LaunchDaemons/` | S1, unchanged | 2 |
| `IPConfiguration.bundle` | `/System/Library/SystemConfiguration/` | S3 `IPConfiguration.bproj` and `bootplib` | 3 |
| `ipconfig` | `/usr/sbin/` | S3 `ipconfig.tproj` | 3 |
| `scutil` | `/usr/sbin/` | S1 `scutil.tproj` | 4 |

Apple's trees are never edited. A change is a patch in `Manifests/<component>/patches` with
its reason, and ADR-1147 says when a patch is allowed.

## What is cut, and why

A cut part has no symbol. A program that needs it stops in dyld with the symbol's name; no
function is exported that returns a made-up answer (ADR-1146).

| Cut | Reason |
|---|---|
| `SCNetworkConnection*.c`, `VPN*.c`, `scutil --nc` | need NetworkExtension and ppp (VPN and dial-up) |
| `SCNetworkInterfaceProvider.c` | uses `IPMonitorControl`, which is cut |
| `SCNetworkSignature.c`, `nat64-configuration.c` | need libnetwork |
| Apple's `SCNetworkReachability.c` | needs libnetwork; replaced by ours (ADR-1148) |
| `CategoryManager*`, `IPMonitorControl*`, and with them `SCNetworkCategoryManager.c` and `SCNetworkSettingsManager.c` | `CategoryManager.c` and `IPMonitorControl.c` need `CFXPCBridge.h` |
| In files that stay, the calls into those two: the primary rank, rank assertion and advisory functions of `SCNetworkInterface.c`; the start of the rank server in `ip_plugin.c`; the category server and its information in `prefsmon.c`; the `scutil` commands over them | their other half is cut. Removed by patch (ADR-1147): the framework functions have no symbol, and the plug-ins keep the state they have in Apple's source while nobody has asserted a rank or a category. `IPMonitorControlPrefs.c` is not part of the cut |
| `SCPreferencesKeychainPrivate.c` | needs the keychain of Security |
| QoSMarking plug-in | needs NetworkExtension policies |
| IPMonitor's agents (`agent-monitor.m`, `configAgent.m`, `controller.m`, `dnsAgent.m`, `proxyAgent.m`), `smb-configuration.c` | need Network.framework's private agents, and `smb_server_prefs.h` of the SMB server |
| `preboot.m` of PreferencesMonitor | copies settings to the Preboot volume through DiskManagement |
| `WiFiUtil.m`, `wireless.c` | CoreWiFi and IO80211; no Wi-Fi driver exists |
| `SCHelper` | needs `Authorization` of Security (ADR-1156); built when Security has it |
| `SCMonitor`, `EventFactory`, `get-network-info`, `SCTest-*`, `liblog_SystemConfiguration`, `netconfig`, `scselect` | not needed for an address on `en0`; `scselect` follows when locations are tested |
| `rtadvd`, `bootpd`, `dhcp6d`, `bsdpc`, NetBoot parts of S3 | servers and network boot, not the client |

`SCNetworkCategory.c` and `CaptiveNetwork.c` name no closed header; step 1 builds them if they
link without a cut file. Each cut file is listed in the component's `sources.md` with its reason when the component is
built, as `Manifests/libsystem_configuration/sources.md` does today.

## Behavior

Claims are about Apple's source, which is what we build. Claims about macOS at run time that
the source cannot settle are in "Open points" with their probe.

### The dynamic store

1. A client reaches the store through the Mach service `com.apple.SystemConfiguration.configd`
   (`SCD_SERVER`, `config_types.h`), with messages that MIG generates from
   `SystemConfiguration.fproj/config.defs`, subsystem 20000. (S1)
2. The open routine carries the client's audit token, set by the kernel
   (`ServerAuditToken` in `config.defs`). The server keeps it with the session and takes the
   client's user id from it (`session.c`, `addClient`). (S1)
3. A client is told of changes in one of three ways: a Mach port (`notifyviaport`), a file
   descriptor (`notifyviafd`), or a callback on a run loop or dispatch queue, which the
   framework builds on the port. None of the three uses `notifyd`. (S1: `config.defs`,
   `SCDNotifierInformViaCallback.c`)
4. When the server is gone (`MACH_SEND_INVALID_DEST` or `MIG_SERVER_DIED`), the framework
   opens a new session and registers the client's keys and notification again
   (`__SCDynamicStoreReconnect`, `__SCDynamicStoreReconnectNotifications` in `SCDOpen.c`), and
   calls the client's disconnect callback if it set one. The store itself is in the server's
   memory and is empty after a restart until the plug-ins publish again. (S1)

### Who may change a setting

5. Writing a store key (`checkWriteAccess`, `session.c`): a key marked write-protected needs
   the entitlement `com.apple.SystemConfiguration.SCDynamicStore-write-access` naming that key
   or a pattern that matches it, for every caller. For other keys the order is: configd
   itself; a caller whose effective user id is 0; a caller with that entitlement as boolean
   true or naming the key. Anyone else gets `kSCStatusAccessError`. (S1)
6. Reading a store key (`checkReadAccess`, `session.c`): a key without access controls is
   readable by everyone. A key with controls can deny callers that hold a listed entitlement,
   and allow only callers that hold a listed entitlement, system processes, or platform
   binaries. (S1)
7. The server learns a caller's entitlements and code signing status from its audit token,
   through `SecTaskCreateWithAuditToken`, `SecTaskCopyValueForEntitlement`,
   `SecTaskCopyValuesForEntitlements` and `SecTaskGetCodeSignStatus`. (S1: `session.c`)
8. Preferences are property lists under `/Library/Preferences/SystemConfiguration`
   (`SCPreferencesInternal.h`). A process with effective user id 0 reads and writes them
   itself. Another process asks the helper `SCHelper`, a launchd service that runs as root
   (`SCHelper_server.c` exits unless `geteuid()` is 0), which admits a caller that holds an
   authorization right, or the entitlement
   `com.apple.SystemConfiguration.SCPreferences-write-access` naming the preferences file.
   (S1)
9. On GRAPHYX an entitlement is granted only by the signing step of the image build and read
   only by the kernel (`Docs/spec/entitlements.md`); user id 0 does not stand in for one. The
   rules of claims 5 to 8 are kept as they are (ADR-1153 to ADR-1156). Step 2 waits for
   Security.framework to export the functions of claim 7 (ADR-1155).

### The address of en0

10. InterfaceNamer names interfaces through the `IONetworkStack` user client of
    IONetworkingFamily, which needs the entitlement of claim 7 in "What Apple publishes".
    (S1: `ifnamer.c`; `Docs/spec/network.md`)
11. KernelEventMonitor reads kernel events from a `PF_SYSTEM`, `SYSPROTO_EVENT` socket and
    publishes interface state, link state included, in the store. (S1: `eventmon.c`; S5)
12. IPConfiguration sends and receives DHCP for IPv4 through `/dev/bpf` devices
    (`bootplib/bpflib.c`) and UDP sockets, and publishes what it learned in the store for the
    service. (S3)
13. IPMonitor chooses the primary service, sets routes through the routing socket, builds the
    DNS configuration that `libsystem_configuration` clients read over XPC, and writes
    `/var/run/resolv.conf`. (S1: `ip_plugin.c`, `dns-configuration.c`, `dnsinfo_server.c`)
14. Name resolution itself is mDNSResponder's and is a later task (ADR-1165).

## State and formats

Formats are Apple's and are not restated here; the sources are the definition.

| What | Where it is defined |
|---|---|
| Store messages | `SystemConfiguration.fproj/config.defs` |
| Store keys and schema names | `SCDynamicStoreKey.h`, `SCSchemaDefinitions.h` |
| Preferences file | `SCPreferences*.c`; a property list read and written by CoreFoundation |
| DNS and network information over XPC | `dnsinfo/dnsinfo_internal.h`, `nwi/network_information_internal.h` |
| DHCP and BOOTP packets, options | `bootplib/dhcp.h`, `bootplib/dhcp_options.c`, RFC 2131, RFC 2132 |
| `ipconfig` requests | `bootplib/ipconfig.defs` |

Data from outside the machine enters in one place, IPConfiguration with `bootplib`: BOOTP and
DHCP packets and their options, ARP frames, classless routes, DNS name lists, ICMPv6 router
advertisements and DHCP for IPv6 messages and options. Data from other processes enters
through the MIG servers of `configd` and `ipconfig`, and the XPC servers of IPMonitor.

## Tests

| Part | Test | Where it runs |
|---|---|---|
| Framework identity | install name, versions and the export list against `Docs/spec/SystemConfiguration-exports.md`, both targets | gate, as `Tools/ci/exports.sh` does for CoreFoundation |
| Store keys, schema, validation | `Tests/userland/SystemConfiguration`: key builders and schema constants against values written from D1 and the public headers | boot, both architectures |
| Store | a private configd on its own service name: open, set, get, remove, lists and patterns, each notification kind, session keys, a second client, limits | boot |
| Access checks | a signed and an unsigned client for each row of claims 5 and 6, expected result from the rule, also after an `exec` and with a closed session | boot |
| Preferences | create, lock, set, commit, apply, unlock, a second writer, a damaged file, as root and as another user | boot |
| Reachability | every flag of the public header against a routing table the test sets up; expected values from D1 and probe R513 | boot |
| Packet and option readers | host suites under `Tests/host`, built with clang and gcc under `-Werror`, ASan and UBSan, expected values from the RFCs of D2; a fuzz target for each reader | host, and 24 process-hours of fuzzing before step 3 merges (ADR-1168) |
| MIG and XPC servers | host tests of each message with lengths, counts and types out of range | host, with a fuzz target |
| Address received | boot with QEMU's user network, whose DHCP server answers; `en0` has the address, the default route and the DNS server it offered, and the store has the service's keys | `Tests/boot/smoke-system-configuration.sh`, both architectures |
| A changed setting reported | a program waits on a key by each notification kind, a second program changes it, the first reports the change and the new value | same script |
| Link lost and back | the emulator's link is taken away and returned; the store's link key, the address and the route follow each time | same script |
| configd restarted | configd is killed; launchd starts it again, a waiting client reconnects and is notified, `en0` has its address again | same script |
| `scutil` | `--get`, `--dns`, `--nwi`, `-r`, and the interactive `list`, `get`, `show`, `n.add`, `n.watch` against the states above | same script |
| Speed | time from link up to address, a store get and set, a notification's delivery; recorded, and CI fails on a regression (`Docs/DESIGN.md` section 1) | boot |

Whether the emulator's link can be switched from the boot scripts is **Not verified**; step 4
settles it before its tests are written.

## What this needs from shared work

Nothing in these areas is changed here. Each pull request repeats the items it meets.

| Area | Need |
|---|---|
| Security (`wp/security-*`) | the headers of Security.framework staged for other components (`Security/Security.h` and what it includes), before the store and the preferences build; `SecTaskCreateWithAuditToken`, `SecTaskCopyValueForEntitlement`, `SecTaskCopyValuesForEntitlements`, `SecTaskGetCodeSignStatus` exported by Security.framework; later `Authorization*` for `SCHelper` |
| launchd (`wp/launchd-*`) | `notifyd` as a service (L6), before step 3; `MachServices` with start on first message and check-in (L2a); `KeepAlive` restart; the keys of the job in claim 6 accepted or ignored by name; a submitted job for tests that run a private configd |
| libxpc | `xpc_connection_copy_entitlement_value` for step 3, `xpc_dictionary_get_audit_token` for Security's `SecTask.c` |
| CFNetwork (`wp/cfnetwork`) | none; CFNetwork's N27 (system proxies) can use `SCDynamicStoreCopyProxies` after step 3 |
| Foundation (`wp/foundation-*`) | none; configd's one Objective-C file uses the runtime only |
| IOKit (`wp/iokit-*`) | IOKit.framework's core library and `IONetworkLib`, before the network configuration objects build (ADR-1159) |
| mDNSResponder (later task) | it reads the DNS configuration that step 3 publishes |

## Probes on a Mac

Requests R510 to R519 are written into `Tests/probes/REQUESTS.md` with their probes in the
step that needs them. None has run.

| Request | Question |
|---|---|
| R510 | names the framework exports on macOS 26.5 that our build lacks, and the reverse (names and counts only, ADR-13) |
| R511 | the framework's and `libsystem_configuration`'s current and compatibility versions as a linked program records them |
| R512 | store results for an ordinary user, root, and an unsigned program: set, remove, notify on `State:` and `Setup:` keys |
| R513 | reachability flags for a local address, a routed address, an unrouted address, a name, loopback and link-local, with and without a default route |
| R514 | which notification a waiting client gets, and how often, when one set changes several watched keys |
| R515 | what a client sees when configd is restarted: error, disconnect callback, the first notification after |
| R516 | the store keys and values of a wired service after DHCP: `IPv4`, `DHCP`, `DNS`, `Global/IPv4`, `Global/DNS` |
| R517 | the order and timing of store changes when the link is lost and returns |
| R518 | preferences results for an ordinary user without authorization: create, lock, commit |
| R519 | `scutil --dns`, `--nwi` and `-r` output formats for the states of R516 |

## Open points

- Which of the launchd keys in the published job the launchd of this tree accepts today. Step 2
  reads `Docs/spec/launchd.md` against the job and lists what is missing.
- Whether CoreFoundation's bundle loader here loads `IPConfiguration.bundle` and finds its
  `load`, `start` and `prime` functions. Step 3 tests it first.
- Whether `/dev/bpf` devices exist in the booted system (`bpfilter 4` is configured,
  `Docs/spec/network.md`). Step 3 tests it first.
- How many names Apple's framework exports on 26.5 (R510).
