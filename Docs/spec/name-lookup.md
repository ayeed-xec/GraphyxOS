<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Name lookup: mDNSResponder as the system's resolver

This spec is the design of name lookup on GRAPHYX: how a program that calls `getaddrinfo`,
or Bonjour's `DNSService*` functions, gets an answer. It says what is built from Apple's
published mDNSResponder, what is left out and why, what is written here, who may use the
service, and how each part is tested. The decisions are ADR-1170 to ADR-1199 in
[../DECISIONS.md](../DECISIONS.md).

The client half exists: `libsystem_info` turns `getaddrinfo` into requests of
`libsystem_dnssd` (ADR-140, ADR-147), and those connect to the UNIX socket
`/var/run/mDNSResponder`. Nothing listens there yet.

The work is five steps after this one, one pull request or more for each (ADR-1170):

| Step | Result | Branch |
|---|---|---|
| 0 | this design | `wp/name-lookup-0` |
| 1 | Apple's core and client server build and run on the host, under tests and fuzz targets | `wp/name-lookup-1` |
| 2 | the platform layer: event loop, sockets, interfaces, clock, log | `wp/name-lookup-2` |
| 3 | DNS settings: from configd's form to the core's servers and search domains | `wp/name-lookup-3` |
| 4 | `/usr/sbin/mDNSResponder` with its launchd job, `/etc/hosts`, and a boot test | `wp/name-lookup-4` |
| 5 | the connection to configd, and a lookup over `en0` | `wp/name-lookup-5` |

Step 5 waits for steps 1 and 3 of [system-configuration.md](system-configuration.md)
(pull request 111). The others wait for nothing. Nothing in this document is built yet.
Statements about a file were checked against that file on 2027-01-02. Statements about
behaviour at run time are **Not verified** until the step that builds the part has run its
tests.

## Sources

| Id | Source |
|---|---|
| S1 | `Services/mDNSResponder`, Apple's mDNSResponder at tag `mDNSResponder-2881.120.11`, commit `641cdf73ef46e1824895cbc44ad8ac7647da2479` (`VENDORS`, `Manifests/mDNSResponder/PROVENANCE`) |
| S2 | the same project at tag `mDNSResponder-2600.140.3`, `https://github.com/apple-oss-distributions/mDNSResponder`, Apache-2.0: the newest release this check found with the directory `mDNSMacOSX`. Read for behaviour; not in the tree, and no line of it is copied (ADR-1171) |
| S3 | `Services/configd/dnsinfo/dnsinfo.h` at `configd-1405.120.5`: the form in which configd publishes DNS settings |
| S4 | `Libraries/libsystem_info/lookup.subproj`: `mdns_module.c`, `search_module.c` (Libinfo-600) |
| S5 | `Docs/spec/launchd.md`, `Docs/spec/system-configuration.md`, `Docs/spec/network.md`, `Docs/spec/os-log.md` |
| D1 | RFC 1034, RFC 1035, RFC 2181, RFC 2308, RFC 5452, RFC 6762, RFC 6763, RFC 6761, RFC 7766 |
| D2 | the manual pages `mDNSResponder(8)` (in S1) and `dns-sd(1)` (in S1), `resolver(5)`, `hosts(5)` |

The RFCs give the expected values of tests.

## What Apple publishes

1. S1 holds the portable half of the macOS resolver: the core (`mDNSCore/mDNS.c`, `uDNS.c`,
   `DNSCommon.c`, `DNSDigest.c`), the server for clients on the UNIX socket
   (`mDNSShared/uds_daemon.c`, `ClientRequests.c`), the client library, and a platform layer
   for POSIX systems (`mDNSPosix`).
2. S1 does not hold `mDNSMacOSX`, the platform layer macOS uses, nor the launchd job. S2
   does.
3. The interface between core and platform is declared and described in
   `mDNSCore/mDNSEmbeddedAPI.h`, section "PlatformSupport interface". With the features of
   ADR-1174 the core and the client server call 47 functions of it.
4. `mDNSPosix.c` waits with `select`, which ends at 1024 descriptors. It rebuilds every
   interface on any change of one, and reads DNS servers from a file in `resolv.conf` form.
   Its `PosixDaemon.c` refuses to run as a daemon on an Apple system.
5. `uds_daemon.c` at this tag does not compile: `resolve_result_callback` names
   `resolve_awdl` and `AWDLInterfaceID`, which the published `uds_daemon.h` does not
   declare. (clang 18, 2027-01-02)
6. The job in S2 has the label `com.apple.mDNSResponder.reloaded`, the user and group
   `_mdnsresponder`, `InitGroups` false, one UNIX stream socket `Listeners` at
   `/var/run/mDNSResponder` with mode 438 (0666), and Mach services for other parts
   of the daemon. It has neither `RunAtLoad` nor `KeepAlive`.

### Licences

| Files | Licence |
|---|---|
| `mDNSCore/*`, and of `mDNSShared` `uds_daemon.[ch]`, `ClientRequests.[ch]`, `mDNSDebug.c`, `GenLinkedList.[ch]`, `utilities/*` | Apache-2.0, by each file's header |
| `mDNSShared/dnssd_ipc.[ch]`, `dns_sd.h`, `dnssd_clientstub.h` | BSD-3-Clause, by each file's header |
| `Clients/dns-sd.c` | the terms of Apple's sample code, which have no entry in `Tools/ci/licence-policy.txt`. Not built (ADR-1196) |

Both names are in `Tools/ci/licence-policy.txt`. No file is added to the vendored tree.

## What is built

| Product | Install path | From | Step |
|---|---|---|---|
| `mDNSResponder` | `/usr/sbin/` | the core and client server of S1, and our platform layer in `Manifests/mDNSResponder/src` | 4 |
| `com.apple.mDNSResponder.plist` | `/System/Library/LaunchDaemons/` | written here from claim 6 | 4 |

Sources of S1 in the daemon: `mDNSCore/mDNS.c`, `uDNS.c`, `DNSCommon.c`, `DNSDigest.c`;
`mDNSShared/uds_daemon.c`, `ClientRequests.c`, `dnssd_ipc.c`, `GenLinkedList.c`, `mDNSDebug.c`.

## What is left out, and why

A part that is left out is refused with the error the client library documents, or has no
entry point at all. Nothing answers in its place.

| Left out | Reason |
|---|---|
| `mDNSPosix/*`, `mDNSShared/PlatformCommon.c` | replaced by our platform layer (ADR-1172) |
| `DSO/*`, DNS push, long-lived queries | off in `mDNSFeatures.h` of this tag; push needs TLS |
| DNS over TLS and HTTPS, resolver choice by program, DNSSEC validation | on macOS the work of closed libraries (`mdns`, Network.framework) |
| the Mach services of the job (`com.apple.dnssd.service` and the others) | their servers are not in S1. The job does not name them, so a look-up of one fails at once |
| `mDNSResponderHelper` | does what needs root: names in preferences, keychain, sleep proxy. None of it is used here (ADR-1176) |
| AWDL and peer-to-peer interfaces, sleep proxy, wake packets, offloaded keepalives | no such hardware or driver; the core asks the platform, which answers that it has none. A request that names such an interface gets `kDNSServiceErr_BadParam` |
| address synthesis for IPv6-only networks (NAT64) | published in S2 only, over closed headers; an IPv6-only network with NAT64 is an open point |
| wide-area registration from System Settings | its settings come from a preference pane that does not exist |
| `ServiceRegistration/*`, `dnsextd`, `nss_mdns`, Java, Windows | other products |
| `dns-sd` | its licence (ADR-1196) |

## Behaviour

Claims about Apple's source, which is what runs here, name S1. Claims about ours are this
design.

### Which way a name takes

1. `getaddrinfo` asks its modules in the order cache, `mdns`, `file` (S4). The module `mdns`
   sends a request for each record type over one shared connection, with a time limit. The
   module `file`, which reads `/etc/hosts` itself, is asked when `mdns` has no answer.
2. A name that ends in `local` is asked by multicast on every interface; any other name is
   asked of a DNS server (S1, `mDNS_StartQuery`). `localhost` is never sent to a server:
   `/etc/hosts` answers it, or nothing does (S1, `mDNS.c`).
3. A name of one label is tried with each search domain in turn (S1, `ClientRequests.c`).
4. An entry of `/etc/hosts` answers before any packet is sent (ADR-1185).
5. Without a DNS server the core gives a unicast question a negative answer that it keeps
   for 60 seconds (S1, `uDNS_CheckCurrentQuestion`), and drops it when a server appears (S1,
   `uDNS_SetupDNSConfig`). A program therefore
   gets an error, not a wait, while the machine has no network.
6. Answers are kept for as long as their time to live says. Two programs that ask the same
   question share one question on the network (S1).
7. A truncated answer is asked again over TCP (S1).

### Who may use the service

8. Every process may connect: looking up a name needs no right, as on macOS (claim 6 of
   "What Apple publishes").
9. The client's effective user id and process id come from the kernel when its connection
   is accepted, never from a message (ADR-1178).
10. A client sees and ends only its own requests: a request lives with its connection, and
    ends with it (S1).
11. Each user can hold 1,024 of the 4,096 connections that the daemon takes. The
    system's own accounts share a reserve that no other user can take (ADR-1179).
12. A client that does not read its answers is cut off after the limit in the published
    source (S1, `udsserver_idle`). The daemon never waits for a client.

### The process

13. launchd makes the socket, holds it while the daemon is not running, and starts the
    daemon at the first connection. The daemon takes the socket with
    `launch_activate_socket("Listeners")`. Started in any other way it says so and exits.
14. It runs as `_mdnsresponder` from its first instruction (ADR-1176).
15. One thread, one kqueue. Everything the core does happens on it (ADR-1173).
16. SIGTERM ends it cleanly: goodbye packets for registered names, then exit. SIGUSR1 turns
    more logging on and off, SIGUSR2 the logging of packets, and SIGINFO writes its state to
    the log (D2).
17. After a crash launchd starts it again at the next connection. Clients see their connection
    end; `libsystem_info` connects again on its next call (S4).

### Names of this machine

18. The machine answers for `<local host name>.local` with its addresses. The name comes
    from the dynamic store in step 5. Until then it is the first label of
    `gethostname`. When that is empty or `localhost`, it is what the machine is and its
    first hardware address, as `Mac-0A1B2C3D4E5F`, because a service needs a target (S2)
    (ADR-1186).

## The platform layer

In `Manifests/mDNSResponder/src`, in C, BSD-2-Clause. One job for each file:

| File | Job |
|---|---|
| `main.c` | takes the socket from launchd, starts core and client server, runs the loop, ends |
| `loop.c` | one kqueue: descriptors, signals, the next deadline |
| `platform.c` | the core's small calls: memory, strings, clock, random numbers, lock, log, what the machine does not have |
| `udp.c`, `tcp.c` | sockets for questions and answers |
| `interfaces.c` | the list of interfaces, and what changed in it |
| `settings.c` | DNS servers and search domains from a `dns_config_t` |
| `hosts.c` | `/etc/hosts` as records of the core |
| `clients.c` | what the client server needs of the loop, and the limit for each user |
| `system.h`, `system_darwin.c` | every call whose form differs between kernels: packet information, interface addresses, the routing socket, peer credentials, launchd |

`system.h` is the seam for tests. The host suites build the same files over
`system_linux.c`, which lives with the tests, so the whole program runs on the host with real
sockets. Only `system_darwin.c` is not covered there, and it holds no decision: it
converts. The parser of routing messages is outside it, in `interfaces.c`.

### Sockets

- One socket for each address family on port 5353, a member of the multicast group on every
  interface that has one, with hop limit 255 (RFC 6762, section 11). The interface is chosen
  for each packet (ADR-1198).
- One socket for each unicast question, on a port the kernel picks at random, closed with
  the question. It is connected to the server, so the kernel drops what comes from any other
  address, and the core compares port and message id (RFC 5452). Another server gets another
  port.
- TCP never blocks: connect, read and write are driven by the loop.
- A packet carries the address and interface it was sent to; without them it is
  dropped.

### Interfaces

A change is found through the routing socket. The new list is compared with the old one, and
only what differs is removed from or given to the core, so a service on `en0` is not
announced again because `en1` changed. Changes that arrive together are handled once, 100
ms after the last and at most one second after the first. An IPv6 address that the kernel
still checks for a duplicate is looked at again each second.

An interface is known to the core by its index. The loopback interface is given to the core
only when no other interface can multicast in the same address family; otherwise a request
for it means "only on this machine". Interfaces between two points take part in unicast
only.

### DNS settings

configd publishes three lists of resolvers (S3): for any question, for a question bound to
an interface, and for a question bound to a service. `settings.c` turns them into the
core's servers and search domains:

| In S3 | In the core |
|---|---|
| `domain`, empty for the default resolver | the domain the servers answer for; the longest match wins |
| `nameserver`, IPv4 and IPv6 | one server each, in order; other families are skipped |
| `port`, 0 for the standard one | 53 when 0 |
| `timeout`, 0 for none given | on the first server of the resolver; 30 seconds when 0 |
| `search_order` | resolvers of the same domain are taken in this order |
| `if_index`, `service_identifier` | the scope of the question they serve |
| `flags`: A and AAAA records wanted | a question for a type no server wants is answered as negative at once |
| `options` `mdns`, with `port` 5353 or no name server | the domain is asked by multicast |
| `search` | of a resolver for any question: the search list, in order, without duplicates; of one for an interface: the same for questions on that interface; of one for a service: not used |
| `generation` | the same number means nothing changed: servers, questions and cache stay |

The settings are acknowledged after they are in force (`_dns_configuration_ack`), which is
when configd tells other programs of the change (S2, S3).

Until step 5 the daemon has no source of settings, and behaves as claim 5 says. It does not
read `/etc/resolv.conf` instead (ADR-1181).

## Patches to the pinned tree

In `Manifests/mDNSResponder/patches`, each with its reason:

| Patch | What |
|---|---|
| `0001` | removes the two names of claim 5 of "What Apple publishes", whose value is false without that interface type |
| `0002` | asks the platform at each accepted connection who the client is and whether it may stay (claims 9 and 11) |
| `0003` | a connection that ends gives back the buffer of a request that was not read to its end |
| `0004` | the platform reads what comes with a request; a request has one socket for its error or none, and sending the error never waits |
| `0005` | an error of a router may be shorter than a good answer (RFC 6886, 3.5): only what is there is read |
| `0006` | a request for the addresses of a name that is not one is answered with "bad parameter", as the other requests are |
| `0007` | the cached answer "there is no NSEC record" has no data, and is no answer to a question for another type |
| `0008` | a record whose time is out of range is freed when it is refused, as with the other refusals |
| `0009` | a record of type TSR has four bytes, and another size is refused, as with an A record |
| `0010` | a record that lives longer than 4,500 seconds, the most that is taken from a packet, is announced as often as others |
| `0011` | an update that waits until its record is at a DNS server is freed with the record |
| `0012` | a record that waits for its goodbye stands for itself once its connection is gone |
| `0013` | a record that lost its name is freed with the data of its last update |
| `0014` | the extra records of a service without a port are taken back with it, as those of other services are |
| `0015` | a record that only a DNS server has is not compared with what others say on the link |
| `0016` | a service without a target has an empty name for it in the log |
| `0017` | the SRV record of a service that has a target again does not keep what it held before |
| `0018` | the records that a younger TSR record replaces are found by a copy of its name |

## State and formats

| What | Where it is defined |
|---|---|
| Messages between client and daemon | `mDNSShared/dnssd_ipc.h`, version 1 |
| DNS messages | RFC 1035, `mDNSCore/mDNSEmbeddedAPI.h` |
| DNS settings | `dnsinfo.h` (S3) |
| `/etc/hosts` | `hosts(5)` |

The daemon keeps nothing on disk.

Data from outside the machine enters through `mDNSCoreReceive`, in DNS messages over UDP and
TCP. Data from other processes enters through `uds_daemon.c`. `/etc/hosts` and the routing
socket are read from root and the kernel, and parsed with the same care.

## Limits

| What | Limit |
|---|---|
| Descriptors of the daemon | 10,240 |
| Connections in all | 4,096. Each can have a second descriptor, the socket for its error |
| Connections of one user | 1,024; all users with an id above 500 together 3,072 |
| Sockets for questions to DNS servers, UDP and TCP | 1,536; a question over the limit is tried again later |
| One message of a client | 70,000 bytes (S1) |
| Records in the cache | 65,536; then the core reuses the oldest it can (S1) |
| DNS servers | 128 (S1) |
| `/etc/hosts` | 16 MiB, 65,536 names, 1,024 bytes for a line |

## Tests

| Part | Test | Where it runs |
|---|---|---|
| Core | `Tests/host/mdns_core`: messages built by hand from the RFCs; fake clock and network. Compression loops, lengths out of range, wrong id and port, truncation, negative answers and their lifetime, aliases, conflict of a registered name, ports of a router | host |
| Client server | the same suite, over UNIX sockets: each request, cut at each byte, in pieces, with each bit changed, too long, several on one connection, descriptors that come with a request, a client that does not read, a client that dies | host |
| Platform layer | `Tests/host/mdns_platform`, `loop_check` and `network_check`: the loop, answers from another server, 5,000 descriptors, signals, sockets, interface changes from recorded and damaged routing messages | host |
| Settings | the same suite, `settings_check`: each row of the table above, change and no change, and nothing leaked by 10,000 changes | host |
| Whole program | `Tests/host/mdns_daemon`: the daemon with Apple's own client library against a DNS server in the test: found, not found, alias, truncated, silent, late, forged, search list, two servers, server changed while a question is open, `/etc/hosts`, two programs with one question, limits of a user | host |
| On GRAPHYX | `Tests/boot/smoke-name-lookup.sh`: launchd starts the daemon at the first request; a service is registered, browsed and resolved over the loopback interface; the daemon is killed and comes back. From step 5: `getaddrinfo` of a name over `en0` with the emulator's DNS server | both architectures |
| Fuzzing | one target for DNS messages, one for client messages, one for routing messages, one for `/etc/hosts` | 24 process-hours before the step that adds the code merges (ADR-1192) |
| Speed | `Tests/host/mdns_daemon`, optimised: the time of a request for a name in the cache and of one that a DNS server answers, each with a new connection, in exchanges of one byte between two processes of the same machine. 4 and 8 were measured, 5 and 17 on a busy machine, on 2027-01-02; the suite fails above 15 and 40 | host; the booted system with step 5 |

Host suites are built with clang and gcc, our files under `-Werror`: with the address and undefined
behaviour sanitizers, and optimised without them. The suite of Apple's code also runs under the memory
sanitizer, which finds reads of memory that nobody wrote.

## What this needs from shared work

Nothing in these areas is changed here.

| Area | Need |
|---|---|
| configd (pull request 111) | `dns_configuration_copy`, `dns_configuration_free`, `dns_configuration_notify_key` and `_dns_configuration_ack` in `libsystem_configuration` (its step 1), and a configuration behind them (its step 3) |
| notifyd (launchd's step L6) | the change of settings arrives as a `notify` name |
| SystemConfiguration.framework | the local host name, the computer name and the primary interface from the dynamic store |
| launchd | the keys of the job: all are implemented (`Docs/spec/launchd.md`) |
| Images | the account `_mdnsresponder`, user and group 65, in `passwd` and `group` |

## Probes on a Mac

Requests R520 to R529 are written into `Tests/probes/REQUESTS.md` with their probes in the
step that needs them. None has run.

| Request | Question |
|---|---|
| R520 | the loaded job: label, keys, user, and whether it runs before the first request |
| R521 | the error and the time of `getaddrinfo` for a name that does not exist, without a network, and with a server that is silent |
| R522 | the order and flags of answers from `DNSServiceGetAddrInfo` for a name with both address types, an alias, and a name in `/etc/hosts` |
| R523 | which names never leave the machine: `localhost`, `x.localhost`, `invalid`, a single label, addresses in text form |
| R524 | search domains: for which names they are used, and in which order |
| R525 | what a client sees when the daemon ends: error, callback, whether `getaddrinfo` in the same process works after |
| R526 | how many connections one user gets, and the error after the last |
| R527 | changes of `/etc/hosts`: after which time they count, and malformed lines |
| R528 | `DNSServiceGetProperty` and the version it gives; the errors of the calls left out here |
| R529 | the speed of a cached and an uncached answer on a Mac |

## Open points

- Whether multicast works on the loopback interface of the booted system. Step 4 tests it
  first, because its boot test rests on it.
- IPv6-only networks with NAT64.
- Whether an account with many connections exists on a Mac that our limit of 1,024 would
  refuse (R526).
