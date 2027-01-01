<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CFNetwork: HTTP, sessions, cookies and caches

`CFNetwork.framework` loads URLs for programs: the C functions for HTTP messages and streams, and the 29
Objective-C classes from `NSURLRequest` to `NSURLSession` that programs use through Foundation (ADR-313,
phase F9 in [Foundation.md](Foundation.md)). Apple does not publish the current one. This is our own
design from public documents, RFCs and measurements. It covers HTTP/1.1, HTTP/2, HTTP/3, TLS, proxies,
cookies, caches and hostile servers.

**Status: N1 in work, nothing else built.** The decisions are ADR-530 to ADR-539. On 2026-12-31 the owner
accepted 531, 532 and 533; the others are proposed. Phases are N1 to N29, some in parts. The design was
checked against the tree on 2027-01-01; what differs is in [Changes since the design](#changes-since-the-design)
and in ADR-1050 to ADR-1052.

## Sources

| Id | Source |
|---|---|
| R80 | probe `Tests/probes/cfnetwork/library`: versions, links, exports, classes |
| R81 | probe `Tests/probes/cfnetwork/bridge`: bridging, copying, equality |
| R82 | probe `Tests/probes/cfnetwork/objects`: values without a connection |
| R83 | probe `Tests/probes/cfnetwork/loading`: requests to a server of our own on 127.0.0.1 |
| L1 | `dyld_info` run by hand on the same Mac: links of Network, `libnetwork`, `libboringssl`, `libquic`. **Not in the results file** |
| H1 | headers of the macOS 26.5 SDK, read, not copied |
| P1 | RFC 9110, 9111, 9112 (HTTP, caching, HTTP/1.1), 9113 and 7541 (HTTP/2, HPACK), 9114 and 9204 (HTTP/3, QPACK) |
| P2 | RFC 9846 (TLS 1.3, July 2026; replaces RFC 8446 and RFC 5246), 9000, 9001 and 9002 (QUIC), 8305 (Happy Eyeballs), 9460 (HTTPS records), 7838 (Alt-Svc) |
| P3 | RFC 6265 (cookies), 7616 and 7617 (Digest, Basic), 6455 and 7692 (WebSocket), 1950 to 1952 (zlib, deflate, gzip), 7932 (brotli) |
| T | this tree at a9107d37, by file |
| T2 | this tree at 2aded27d (2027-01-01), by file; used only in [Changes since the design](#changes-since-the-design) |

R80 to R83 are one file,
`Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`: **macOS 26.3 (25D125)**, arm64, and x86_64 **under
Rosetta**. The target is 26.5. Every measured statement here holds for 26.3 only until the probes run
again, and says nothing about an Intel Mac.

A measured statement quotes a check, such as R83 `framing chunk-no-end`. A documented one names its RFC
section or header. Everything else is a decision or an **assumption** and says so. Error numbers without
a domain are in `NSURLErrorDomain`.

## Changes since the design

The design was written at a9107d37. On 2027-01-01 it was read again against 2aded27d (T2), 436 commits later.
No decision of ADR-530 to ADR-539 changes. Three new decisions are ADR-1050 to ADR-1052. The text below this
section is the design as accepted; where a row here contradicts it, this row holds.

| # | The design says | Today (T2) | Effect |
|---|---|---|---|
| C1 | CoreFoundation calls a null pointer when CFNetwork is missing; N3 to N6 wait for the patch | On main since f770f44b: `Manifests/CoreFoundation/patches/0017-socket-streams-without-cfnetwork.patch` returns no streams | N3 is startable after N2. Open point 14 is done |
| C2 | Foundation F1b is in work | F1a, F1b and F1c are on main. No class of F2 to F6 is: no `NSURL`, `NSDate`, notifications, `NSRunLoop`, `NSStream`, `NSOperationQueue` | N7 and later still wait. The order is Foundation's: `NSURL` and streams first, then queues, then our classes |
| C3 | `libcommonCrypto` is not a library | `/usr/lib/system/libcommonCrypto.dylib` is built (experimental) | None: TLS and Digest call libcorecrypto directly, as planned |
| C4 | RSA-PSS with SHA-384 and SHA-512 is missing | `ccrsa_verify_pss_digest` takes any digest (`ccrsa.h`) | N17 no longer waits for it |
| C5 | Security: design only | The same. No `SecTrust`, no trustd, libDER as headers only | N18a waits, as planned. Until then `https` fails closed, and N5 has the test that proves it |
| C6 | Differential test of N1 against a parser in Python | `Tools/ci/check-host-tools.sh` refuses `python3` in a suite | ADR-1050: the second parser is C, in the test tree only |
| C7 | The 60 s fuzz step is modelled on `apfs.yml` | That step is in `corecrypto.yml` ("APFS fuzz smoke"); `apfs.yml` is the nightly run | N1 adds its 60 s step to `corecrypto.yml` and its nightly run to a workflow of its own |
| C8 | Cookie, cache, login and proxy rules come with their classes (N8, N10, N6, N16) | The rules are plain C and need no class | ADR-1051: each rule set lands as a fuzzed C file before its class; the class then only wraps it |
| C9 | Boot tests: server and client in one image on 127.0.0.1 | Still the only network an image has. QEMU is started with `-nic none` and a bare `e1000e`, no program gives `en0` an address, and no test has sent a packet through the card | ADR-1052: loopback is the boot test; a fetch from outside the image waits for an address on `en0` |
| C10 | Sources in `Frameworks/CFNetwork` | `Tools/ci/check-arch.sh` compiles every `Frameworks/*/src/*.c` for three architectures without system headers and allows only the calls in `System/surface.h` | The N1 core lives in `src/` and uses no libc function at all. Files that need CoreFoundation, sockets or dispatch live in sub-directories, as Foundation's Objective-C does |
| C11 | ADR numbers and probe numbers | ADR-1050 to ADR-1069 and R420 to R439 are reserved for this work | New decisions and measurements use them |

Checked and unchanged: the 951 names and the 106 re-exports (no new probe run; 26.5 is still not measured), the pins of
picotls, nghttp2, ngtcp2, nghttp3, sfparse and brotli (each is looked at again when its phase starts), the forge
has no key for a list of re-exported symbols, `network_cmds`, `configd` and `mDNSResponder` have no sources in
their manifests, and the licence policy.

### Pull requests

The phases keep their numbers. They reach main in this order; each pull request is one row and is merged before
the next starts.

| Pull request | Phases | Contains | Needs | Proven by |
|---|---|---|---|---|
| 1 | N1 | The HTTP/1 core in `src/`: response and request heads, fields, body framing, chunks, trailers, the limits, request checks (D1), origin from an address (rule b); this section; ADR-1050 to 1052 | nothing | host suites with exact values, every split of every case, the second parser, fuzzers, the architecture gate |
| 2 | N2 | The framework, `CFHTTPMessage`, the list of 951 names and its gate | PR 1 | the image: a test program; the gate on both architectures |
| 3 | N3, N4 | Socket streams for CoreFoundation, CFNetwork's errors, RFC 8305, `CFHost` for numbers and `/etc/hosts` | PR 2 | hostile server on the host; in the image on 127.0.0.1 |
| 4 | N5 | `CFReadStreamCreateForHTTPRequest`, connection reuse, gzip and deflate, the limits of waits; `https` refused | PR 3 | the R83 cases against the hostile server; a fetch in the image; the refusal test |
| 5 | N6 and the rule cores of N8, N10, N16 | `CFHTTPAuthentication` (Basic, Digest); cookie, cache and proxy rules as C files (ADR-1051) | PR 4 | host suites and fuzzers for each rule set |
| 6 | N17 | picotls core, the binding to libcorecrypto, the wrapper with the three records; not reachable from a program | PR 1 for the build pattern only | RFC 8448 traces, a second implementation as a test tool, the four refusal tests |
| 7 | N19, host part | nghttp2 with our limits over the N17 engine; not reachable | PR 6 | one test per flood, a second implementation as a test tool |
| later | N7 to N16 classes, N18a to N18d, N19 in the loader, N20 to N29 | as the phase table says | Foundation's `NSURL`, streams and queues; Security S3 and S5c | as the phase table says |

### What N1 settled

- **Files.** `http1.[ch]` has messages, `url.[ch]` has addresses and the one definition of origin (rule b). Both take a
  pointer and a length, allocate nothing and call no library.
- **Length fields.** Several equal lengths are one length, also in a list, as the classic loader has it (R83
  `length-twice-same`, `length-list`). A length that is no number counts for more than two that differ, in any order.
- **Lines that end with LF alone** are accepted in a head and in trailers (R83 `bare-lf`, RFC 9112 2.2), not around
  chunks (R83 `chunk-bare-lf`).
- **Status line.** Exactly three digits from 100 to 999. More than one space is accepted (R83 `status-extra-space`);
  `000` is refused, which the classic loader accepts. `HTTP/2.0` in text is refused (D2); classic reads it as 1.x.
- **CONNECT.** Any 2xx opens the tunnel, a 204 too (RFC 9110 9.3.6).
- **Requests.** A control byte other than CR, LF and NUL in a value is sent as the caller gave it: D1 refuses only what
  ends a line or a message.
- **Origins.** A second `@`, a backslash, an escaped byte in the host, port 0 and a zone in a literal are refused. Two
  spellings of one address are two origins: when in doubt nothing is shared.
- **Fuzzing hours.** ADR-539 does not say which hours. We count the hours that fuzzer processes of one parser ran,
  on unchanged source, added up over processes; the pull request says how many in which time.
- **Speed**, on a cloud machine with x86_64, clang 18 -O2, median of 31 runs: a head of 10 fields (479 bytes) takes
  0.70 us and one of 100 fields (4,979 bytes) 6.2 us to find, parse and frame. It was 1.77 us and 17.7 us before the
  scans read eight bytes at a time. Apple's numbers are **not measured**; N2 brings the probe.

## What macOS does

### The library

1. Install name `/System/Library/Frameworks/CFNetwork.framework/Versions/A/CFNetwork`, current version
   3860.255.51, compatibility 1.0.0 (R80 `id`). The 26.5 SDK says 3860.255.21 (R80 `tbd`).
2. 951 exports, none a re-export: 851 C names, 273 of them in public headers, and 100 Objective-C names,
   62 of them in public headers (R80 `export-total`, `export-count`). No C++ and no Swift names.
3. 154 classes, 31 public and 123 private (R80 `class-count`).
4. It links 36 libraries (R80 `link-count`). Plain: CoreFoundation, Security, SystemConfiguration, IOKit,
   libSystem, libobjc, libc++, `libapple_nghttp2`, `libcompression`, `libicucore`, `libsqlite3`, `libz`.
   Upward: Foundation, CoreServices, Network. Most of the rest are weak and private.
5. Foundation links CFNetwork plainly (R80 `link image=Foundation`), and CoreServices re-exports the whole
   library (R80 `link image=CoreServices kind=reexport`).
6. **Foundation re-exports 106 names of CFNetwork, one by one**: 60 `OBJC_` names and 46 constants such as
   `NSHTTPCookieName`; the same names on both architectures, each under its own name (R80 `reexport`,
   `reexport-count`). A small program built with `-framework Foundation` binds
   `Foundation/_OBJC_CLASS_$_NSURLSession` and has no load command for CFNetwork (tried by hand).
7. TLS and QUIC are not in CFNetwork's plain links. `Network.framework` and `/usr/lib/libnetwork.dylib`
   are one library (same UUID), which links `libboringssl.dylib` and `libquic.dylib` upward, and `libapple_nghttp2` plainly (L1). So the
   Mac keeps TLS, QUIC and HTTP/2 framing in separate libraries. Which of them a given load uses was not
   measured.

### Objects

8. No networking class is bridged to a CFNetwork C type (R81 `cf-bridge`). Only the HTTP read stream is an
   `NSStream` (R81 `cf-kind name=CFReadStream-http`). ADR-293 needs no new bridge for F9.
9. Two requests are equal when only body or timeout differ (R81 `equal case=request-body`,
   `request-timeout`). Responses compare by identity, cookies and credentials by value (R81 `equal`).
10. Defaults: GET, 60 s, 6 connections per host, TLS 1.2 to 1.3, cookie policy 2,
    `usesClassicLoadingMode=1` (R82 `request`, `configuration of=default`).
11. A header value with a bare line feed is dropped, but a header **name** with one is kept (R82
    `header-set case=newline-value`, `newline-name`). A method may contain CR LF (R82 `method`).
12. Cookies: at most 400 days; name and value at most 4096 bytes together; a Secure cookie from http is
    refused; `__Host-` is not enforced; the parser accepts `domain=.com` (R82 `cookie-parse` cases
    `max-age-huge`, `name-10-value-4086`, `secure`, `host-prefix-insecure`, `public-suffix-com`). Whether a
    store then keeps such a cookie was not asked.

### Loading

`NSURLSession` has two loaders. The header documents `usesClassicLoadingMode`: default YES, NO may become
the default, and FTP and pipelining exist only in the classic one (H1).

| Case (R83) | Classic, the default | Modern |
|---|---|---|
| CR LF in a header name or method (`head field-X-A_X-B`, `method-G_X_y`) | **sent as it is** | the process ends with a signal |
| GET with a body (`head get-with-body`) | error -1103 | the process ends with a signal |
| Bad status line (`framing garbage`, `status-9.9`) | **200, the input as body, HTTP/0.9 style** | -1017 |
| Chunked body without its last chunk (`framing chunk-no-end`) | **200** | -1005 |
| Length and chunked together (`framing length-and-chunked`) | -1005 | reads the chunks |
| Chunk extension (`framing chunk-extension`) | -1017 | accepted |
| `Content-Length: abc` | empty 200 | -1017 |
| A CR alone in a header (`framing header-bare-cr`) | ends the line | -1017 |
| 303 after HEAD (`redirect 303-HEAD`) | GET | HEAD |
| The program's own `Cookie` field, redirect to another host (`redirect cross-host-302`) | **sent** | dropped |
| Private memory cache (`cache`) | used | never used; reason unknown |
| Wrong gzip checksum (`encoding gzip-bad-check`) | accepted | -1015 |
| Refused password, default handling (`auth basic-refused-always`) | 5 requests, then the 401 | **101 requests**; the server accepted after 99 |
| Second request of a login (`auth basic`) | new connection | same connection |
| `expected` for a gzip body (`encoding gzip`) | decoded size | size on the wire |
| No URL (`error address-no-url`) | -1002 | exception |

Both: 20 redirects, then -1007 (`redirect loop`); `Authorization` is dropped on every redirect, custom
fields are sent to the new host (`cross-host-302`); two different lengths give -1017
(`length-twice-other`); a cut gzip body is delivered without an error (`gzip-cut`); **no limit was found**
for a 5 MB head, 10,000 fields or 20 MB from 19 KB of gzip (`header-size-5000000`, `header-count-10000`,
`gzip-20-mb-of-zeros`).

The first TLS message (R83 `tls-hello`, `tls-extension`) offers TLS 1.3 and 1.2, ALPN h2 and http/1.1,
the groups X25519MLKEM768, X25519, P-256, P-384 and P-521, and certificate compression.

**Not measured:** any finished TLS connection, HTTP/2, HTTP/3, proxies, DNS failures, the shared stores,
the disk cache, background sessions, Bonjour, FTP. Statements on those come from RFCs and headers.
L1 was read on arm64 only.

## Design

### Shape

```mermaid
flowchart TB
  App["Program"] --> F["Foundation"]
  subgraph CFN["CFNetwork.framework"]
    Obj["Objective-C classes, N7 to N15"] --> Load["Classic loader, N11"]
    CAPI["C functions, N2 to N6"] --> H1c
    Load --> H1c["HTTP/1 core, N1: plain C, no allocation"]
    Load --> H2c["HTTP/2, N19"]
    H1c --> Conn["Connections: sockets, N3"]
    H2c --> Tls["TLS, N17"]
    Tls --> Conn
  end
  App --> CFN
  F -- "plain link, re-exports names" --> CFN
  CFN -. "upward" .-> F
  CFN --> CF["CoreFoundation"]
  CFN --> Sec["Security: SecTrust"]
  Tls --> CC["libcorecrypto, ours"]
```

One loader serves the C stream functions and the sessions. The parts that read bytes from the network are
plain C files without CoreFoundation, so that the same files run under a fuzzer on Linux.

Work of one session runs on one serial dispatch queue; delegates are called on the program's
`NSOperationQueue`. A connection belongs to one session's queue and is never touched from another.

### Rules that hold for every path

A list of known cases is never complete. These rules decide every case, also one that nobody has thought of. A
phase that adds a path names the rule it falls under, and its review checks that first.

| | Rule | How it is enforced |
|---|---|---|
| a | **Secure means three positive records.** A connection carries `https` data only when it has recorded: the certificate chain was received, the signature of the handshake was checked with that certificate's key, and Security gave a positive result (or the program accepted the challenge). Missing is the same as failed. A resumed connection carries the three records of the first one with their expiry | One structure, three fields that start as "no", one function that reads them before the first byte of a request. The same function for TCP, proxies, WebSocket and QUIC. A test leaves out each record in turn |
| b | **One definition of origin**: scheme, host in lower case, port with the default filled in. One function compares it, for credentials, a `Cookie` field, bodies, other fields, tickets, connections and `Alt-Svc`. **One exception, by standard and measurement:** cookies in a store match host, path and `Secure`, not the port (RFC 6265 8.5; R83 `cookie other-host-other-port`) | No other code compares hosts. A test changes scheme, host and port one at a time for every user of the function |
| c | **Every setting works, fails the task by name, or is absent**: on sessions, requests, tasks, streams, caches and in the proxy dictionary. A key or value we do not know fails | The [settings](#settings) table is also data in the code; a test walks the public headers |
| d | **Every wait and every buffer has a limit of its own.** No limit relies on another one that a default may set to days. **One exception:** a longer timeout for requests that the program chose itself is obeyed | The [limits](#limits) table; a test per row reaches the limit and one step more |
| e | **Every body end is proven, or the body is an error**: the length was reached, the last chunk was read, HTTP/2 or HTTP/3 ended the stream, the compressed stream ended with its check. A body that ends with the connection is proven only by `close_notify` over TLS (RFC 9112 9.8). Over plain TCP the normal end of the connection is all there is: it is accepted, a reset is not, and the body is never cached | One function ends a body and takes the proof as its argument |

### How it links and loads (ADR-530)

| Direction | Link | Since |
|---|---|---|
| CFNetwork to CoreFoundation, libSystem | plain | N2 |
| CFNetwork to Foundation | `deps.upward` | N7, the first class |
| Foundation to CFNetwork | plain | N7 |
| Foundation's 106 re-exported names | symbol by symbol | N7, each name with its class |

- Before N7 the framework has C functions only and does not touch Foundation. N2 to N6 can therefore land
  while Foundation is still in work.
- The build has no way yet to re-export single symbols. The forge has `reexports` for whole libraries and
  `alias_lists`; there is no key for a symbol list (T: `Tools/forge/src/manifest.rs`). Apple's linker
  documents `-reexported_symbols_list` in `ld(1)`, and the tree builds that linker (`Tools/toolchain/ld64`).
  LLVM's linker declares the option and hides it from its help (`lld/MachO/Options.td`); treat it as absent.
  N7 adds the key and links Foundation with ld64, as libdispatch is (T: its manifest). ld64 refuses the option
  together with `-exported_symbols_list` (ld64-957.1, `src/ld/Options.cpp` 3897 to 3901), so the forge rejects a
  manifest with both, and the new key selects ld64 as upward links and `alias_lists` do (T: `ninja.rs` 205).
  **This is the riskiest build step and is tried first in N7.**
- `Foundation.tbd` lists the 106 names as Foundation's, because that is where programs bind them.
- CoreFoundation finds three socket and three URL functions of CFNetwork with `dlopen` and `dlsym`
  (T: `CFUtilities.c` 527, `CFSocketStream.c` 118 to 177, `CFURLAccess.c` 53 to 56). The names are exported on
  the Mac (R80). They stay that way.
- **A fault today:** without CFNetwork, `CFStreamCreatePairWithSocket`,
  `CFStreamCreatePairWithSocketToHost` and `CFStreamCreatePairWithPeerSocketSignature` log and then call a null
  pointer (T: `CFSocketStream.c` 157 to 191; found by reading, not run). Supplying the function in N3 is not enough,
  because `dlopen` can still fail. CoreFoundation needs a **permanent** check that returns no streams. It is a
  patch of its own, done by the Foundation work after its current phase, and N3 to N6 wait for it (ADR-530).
- The commit that creates `Frameworks/CFNetwork` (N1) also changes `Tools/ci/layout.txt` and
  `Docs/DESIGN.md` 3.2 (ADR-313).

What Foundation must have first, per phase, is in [Phases](#phases). Nothing Objective-C can start before
F1b and `NSURL` (F4).

### Classic first, and what NO does (ADR-531)

The classic loader is the default for programs built with this SDK (R82), so it comes first. The modern one
is N23. Until then a program can still ask for it:

| `usesClassicLoadingMode = NO` before N23 | Problem |
|---|---|
| A. Use the classic loader and say nothing | Pretends. Rejected (ADR-305) |
| B. Leave the property out | The program stops with "unrecognized selector" on a harmless line |
| C. Raise when the session is made | Same, a little clearer |
| **D. Keep the value; every task of that session fails with one named error** | **Recommended.** Visible, testable, no crash |

D is the general rule for **every** setting that asks for a part we do not have. The task ends with
`NSURLErrorUnsupportedURL` (-1002) for a scheme, and with `NSURLErrorUnknown` (-1) for a setting. The
error's description names the setting.

#### Settings

N11 brings the complete table, one row per property. This is its shape; "fails" means the value named, the
default always works.

| Where | Works | Fails the task by name until its phase | Absent |
|---|---|---|---|
| Configuration | timeouts, cache policy, additional fields, connections per host, own cookie, cache and credential stores, `HTTPShouldSetCookies`, accept policy, `protocolClasses` (N14a), `waitsForConnectivity` (N11) | `usesClassicLoadingMode` NO (N23), `connectionProxyDictionary` (below), TLS versions that leave no 1.3 (N18a, N28), `enablesEarlyData`, `requiresDNSSECValidation`; NO for cellular, expensive, constrained or ultra-constrained access, because we cannot tell what a network costs | background, shared container, launch events, `discretionary` |
| `NSURLRequest` | URL, method, fields, body, body stream, timeout, cache policy, `HTTPShouldHandleCookies`, main document | the same four access limits set to NO, `requiresDNSSECValidation`, `attribution` other than developer, `allowsPersistentDNS`, `cookiePartitionIdentifier` | archiving (F5) |
| Task | delegate, description, `progress` | `earliestBeginDate` until it works (F3) | resume data until N13 |
| Values that H1 calls a hint | `networkServiceType`, `priority`, `prefersIncrementalDelivery`: kept and read back. They promise nothing, so nothing is pretended. Which other values qualify (`assumesHTTP3Capable`, `HTTPShouldUsePipelining`, the expected byte counts) is decided in N11 from the header's text; in doubt they fail | — | — |
| Streams | what N3 and N5 list | — | any other property: setting it returns false |
| Proxy dictionary | HTTP host, port, enable (N16); HTTPS (N18c); exception list and simple host names (N16) | SOCKS, PAC address or script, automatic discovery, and **any key or type we do not know**. Never a direct connection instead | — |
| `NSURLCache` | memory capacity | — | disk, see [cache](#cache) |

A test walks through the public headers of all these classes and through the key names in
`CFProxySupport.h`, and fails for one that is not in the table.

Constructors for things that do not exist are absent, not empty: `sharedHTTPCookieStorage`,
`sharedURLCache`, `sharedCredentialStorage` and `backgroundSessionConfigurationWithIdentifier:` until
their phase. Until N24, `defaultSessionConfiguration` has no cookie store and no cache, as the property
shows. A program can set its own.

Differences between the loaders that programs notice, and that N11 to N23 therefore test one by one: order
of header fields, `expected` size, method after 303, the cache, the number of delegate calls in a login,
and exceptions instead of errors.

### Where we refuse and macOS does not (ADR-532)

Decided (ADR-532): we refuse these with an error, never with a crash. The one exception is D16.

| # | Case | macOS classic | Ours | RFC |
|---|---|---|---|---|
| D1 | CR, LF or NUL in a method, header name, value or target | sent, in names and methods | task fails, -1000, nothing is sent | 9110 5.5, 9112 11.1 |
| D2 | Status line that is not HTTP/1.x | 200 with invented fields | -1017 | 9112 4 |
| D3 | Chunked body without the last chunk | 200 | -1005, after the data | 9112 8 |
| D4 | CR alone in a head | line end | -1017 | 9112 2.2 |
| D5 | Bad or negative Content-Length | empty 200 | -1017 | 9112 6.3 |
| D6 | Cut gzip, deflate or brotli body | delivered | -1015, after the data | 1952 2.3 |
| D7 | Wrong gzip checksum | delivered | -1015, after the data | 1952 2.3 |
| D8 | Head over 1 MiB, one line over 64 KiB, or over 2,000 fields | accepted; one line of 5 MB was (`header-size-5000000`) | -1103 | 9110 5.4 leaves the limit to us |
| D9 | Expansion over 200 to 1 once 64 MiB are out | accepted up to the 20 MB tested | -1015 | none |
| D10 | Refused password | classic 5 requests; modern 101, until the server accepted after 99 refusals. Whether modern would ever stop is unknown | at most 5 requests per task for the same credential, then the 401 is delivered | none |
| D11 | `Cookie` field set by the program, other **origin** (rule b), so also https to http on one host | sent to another host or port | dropped, as modern does | 9110 15.4 |
| D12 | Cookie with a domain attribute, no list of public suffixes | a foreign domain is refused by the store, a parent domain is not known | a domain that does not match is refused; every other cookie is kept for the exact host only, see [cookies](#cookies) | 6265 5.3 steps 5 and 6 |
| D13 | Space before the colon, no colon, or NUL in a value (`framing header-space-colon`, `header-no-colon`, `header-nul`) | the line is dropped; NUL is kept | -1017 | 9112 5.1, 9110 5.5 |
| D14 | Redirect from https to http | not measured | **any redirect that would resend a body** fails the task, -1011: 307 and 308, and 301 and 302 for every method but POST (R83 `301-PUT`, `302-PUT`). Without a body to resend: followed, but only `Accept`, `Accept-Language` and `User-Agent` of the program's fields go along | 9110 15.4 |
| D15 | Any transfer coding but one `chunked`: unknown, stacked (`gzip, chunked`), `chunked` not last or twice, `identity`, or any of them on HTTP/1.0 | accepted; the inner coding is not decoded (`chunked-gzip-list`, `chunked-identity`, `chunked-on-1.0`) | -1017 | 9112 6.1 calls the HTTP/1.0 case faulty; stacked codings are allowed by it, but we never ask for them |
| D16 | Chunk extensions | refused, -1017 | skipped within the line limit, as modern does | 9112 7.1.1 |
| D17 | `__Host-` or `__Secure-` cookie that breaks its rules | accepted | refused | none in RFC 6265 |
| D18 | Body over 1 GiB for a completion handler | no limit known | -1103; downloads and delegates have no such limit | none |
| D19 | Body that ends with the connection | not measured over TLS | https: -1005 without `close_notify`. Never cached, http too | 9112 9.8 |

D14 comes with `https` (N18a). Its code is `NSURLErrorBadServerResponse` (-1011), and the description names the redirect rule.
Not -1022: that code names App Transport Security, which comes only with N18d, and a program or its user would look for
a setting that does not govern this. Not -1200: the TLS connection was good.

The limits in D8, D9, D10 and D18 are our choice, not measurements. D8 is above anything we know of, but a program
that works on a Mac could fail here. D3, D6 and D7 also hit old, careless servers. To go back to the
Mac's behaviour, each row is one switch in one file and one test; D1 should stay in any case.

Where classic is stricter than modern (length with chunked) we copy classic. Chunk extensions are the exception:
RFC 9112 7.1.1 says a recipient MUST ignore unknown ones, so we skip them within the line limit (D16). Folded
lines are joined with one space, as classic does (R83 `framing header-fold`) and as RFC 9112 5.2 demands.

### HTTP/1.1 (N1, N5, N11)

- **N1 is a parser with limits**, called with a pointer and a length. It never reads past the length,
  allocates nothing and keeps its state in a structure of fixed size. It can stop at any byte and go on.
- All arithmetic on lengths uses checked 64-bit operations. A length or chunk size that does not fit is an
  error, not a large number.
- Framing follows RFC 9112 6.3 with the choices in ADR-532. After any framing error the connection is closed
  and never used again. A connection with bytes left over after a response is closed too.
- Reuse and retry as measured: GET once more when a reused connection dies, POST and PUT never (R83
  `connection stale-get`, `stale-post`). At most 6 connections per host.
- Requests that got no answer at all: three tries (R83 `framing nothing`), for safe methods only.
- `gzip` and `deflate` go through `/usr/lib/libz.1.dylib`, which is in the tree. `br` needs N20.
- A connection serves one origin only. HTTP/2 allows more (RFC 9113 9.1.1); we do not use that.
- Address choice follows RFC 8305: both families, a short head start, the first that connects wins.

### TLS (ADR-533, ADR-534)

ADR-12, as amended on 2026-12-07, says: no BoringSSL, and TLS uses our own primitives. That leaves the
protocol itself.

| Option | Licence | Version looked at | Verdict |
|---|---|---|---|
| BoringSSL, as Apple does | Apache-2.0 | 0.20261208.0 | Brings its own cryptography; against ADR-12 |
| OpenSSL | Apache-2.0 | 4.1.1 | The same, and very large |
| s2n-tls | Apache-2.0 | 1.7.17 | Needs an OpenSSL-like library below it |
| Mbed TLS | Apache-2.0 or GPL-2.0 or later | 4.3.0 | Own cryptography. Our policy refuses an expression with GPL inside (`Tools/ci/licence-policy.txt`) |
| rustls | Apache-2.0, ISC or MIT | 0.23.49 | Rust in a base framework: a new runtime for every program |
| coreTLS | Apple's, licence text per file not checked | coreTLS-167 | Names TLS 1.3 in a header; whether it implements it was not checked. Its use in Security is old |
| **picotls**, core files only | **MIT** | 599baf2f (9 December 2026; no releases) | **Recommended.** TLS 1.3 in C; cryptography comes in through tables of functions; it also hands out bare messages, which QUIC needs |
| Our own | BSD-2-Clause | — | Fallback. Full control, but a new implementation of the most attacked protocol |

**What our cryptography has today** (T: `Kernel/libcc_kext/include/corecrypto`, built as
`/usr/lib/system/libcorecrypto.dylib`):

| Needed by TLS 1.3 | Present | Note |
|---|---|---|
| X25519 | yes | `cccurve25519.h`. The check for an all-zero result, `ccx25519_verify_zero`, is a **separate call**: a rule for the binding |
| P-256, P-384 (key exchange, ECDSA verify) | yes | `ccec.h`, `ccp384.h` |
| AES-GCM 128 and 256 | yes | `ccgcm.h` |
| ChaCha20-Poly1305 | yes | `ccchacha20poly1305.h` |
| HKDF, SHA-256, SHA-384 | yes | `cchkdf.h`, `ccsha2.h` |
| ML-KEM-768 | yes | `ccmlkem.h`. TLS's X25519MLKEM768 is a plain joining of both and is **not** our `ccxwing.h` |
| RSA-PSS with SHA-384 and SHA-512 | **no** on main | in work on `wp/commoncrypto-publickey`; Security S3 waits for the same |
| One-block AES and ChaCha20 for QUIC headers | the ciphers are there | the use is new, N21 |

`libcommonCrypto` is not a library yet (Group C). TLS calls libcorecrypto directly and does not wait for it,
except through Security.

**Rules for the binding (N17).**

- picotls has two silent skips (`lib/picotls.c` at the pinned commit). With no certificate callback it accepts any
  certificate (3568). If the callback returns success without setting the signature check, it accepts
  the handshake **without checking who holds the key** (3707 to 3712), so a copied public certificate is enough.
  Our wrapper therefore owns the callback, sets the signature check itself, records both results (rule a), and fails when the
  handshake ends without both. It refuses to start without a trust function. The library is static, inside CFNetwork, with
  no exported name.
- Tests in N17 and again through the loader in N18a: a valid chain with a wrong signature; a valid chain signed with another
  key; a trust function that sets nothing; no trust function.
- `ccx25519_verify_zero` is called after every X25519 result, also inside X25519MLKEM768. Test: the points of low order.
- `max_buffer_size` is set to 128 KiB. Its default 0 means unlimited (`picotls.h` 977 to 979, `picotls.c` 6212). Test: a
  handshake message one byte longer, and one that announces 2^24.
- `require_dhe_on_psk` is set (`picotls.h` 985 to 987), so a resumed connection has fresh keys.
- Only the core files are vendored: no minicrypto, cifra, micro-ecc, OpenSSL or mlkem-native. picotls has **no
  LICENSE file** at its root; the MIT text is in the file headers and the README says so. N17 checks the headers one by one.
- Early data (0-RTT) is off. It can be replayed (RFC 9846), and no measured program asks for it.
- **Resumption.** A resumed handshake has no certificate, so Security is not asked again. A ticket is therefore kept
  only from a connection with a positive result from Security, never after an exception by the program. It is bound to the session
  object, the origin, the proxy, the TLS settings and the trust result, and it dies at the earliest of: its own
  lifetime, the end of the certificate, and one hour after the evaluation. It stays in memory and is used once.
- **Reusing a live connection** follows the same binding: same session object, origin, proxy and settings, and within one hour
  of the evaluation. The hour limits **new** reuse: after it no further request starts on the connection. A running
  download, stream or WebSocket is not cut.
- **An exception by the program** serves only the task that got the challenge. If the connection was closed while the
  delegate decided (see [limits](#limits)), the acceptance also holds for that task on a new connection, when the origin
  is the same and the server sends exactly the same chain, byte for byte. The signature check runs again on the new
  connection (rule a). Any other chain is a new challenge.
- **Closing.** We send `close_notify` before closing. If the server closes without one, a body with a proven end stands,
  any other is -1005 and is not stored (D19, RFC 9112 9.8).
- No certificate compression, no ECH at first. Both are visible in the first message, listed as differences.

**Who decides on trust.** Security does: `SecTrust` with the SSL policy and the host name, phase **S5c** of
the Security design. Without an answer the connection fails. CFNetwork has no list of roots and no fallback.

- S5c accepts only chains to anchors that the program gave. So `https` to **public sites needs S6** too.
- Until N18a, `https` fails with -1200 before a byte is sent. It never falls back to `http`.
- `kCFStreamPropertySocketSecurityLevel` exists in CoreFoundation already; setting it returns false until
  N18b.
- Revocation is Security's phase S8, which needs CFNetwork. The daemon of S8 uses N5 over `http` (that is how
  OCSP and CRL addresses usually look), so there is no circle at run time. trustd must not link CFNetwork before S8.
- App Transport Security: a rule for programs with a bundle. A program without one may use `http` (R83 `program`, `head`).
  Rules for other hosts were not measured and Apple's page was not readable for us; N18d measures them
  and brings them; until then nothing is blocked, which the release notes say.

**HSTS** (RFC 6797): a server can ask that only `https` is used for its host. Whether `NSURLSession` on macOS obeys
was not measured. Ours does **not** until N29: a stated difference if macOS does. A program that asks for `http` gets `http`.
N29 needs a place to keep the hosts, so it comes with or after N24, or keeps them per session in memory.

**TLS 1.2.** macOS offers it; picotls has no 1.2 handshake. Decided (ADR-533): N18a speaks 1.3 only and fails with
-1200 against older servers; a client for 1.2 with ECDHE and AEAD ciphers only is a later phase of its own
(N28), after counting which servers need it.

### HTTP/2 (N19, ADR-535)

`nghttp2` 1.72.0 (MIT, commit f3ba7e87). macOS links a library named `libapple_nghttp2`
(R80), which by its name is the same project. Alternative:
our own framing and HPACK, about the most attacked parser in the stack after TLS; rejected, because
nghttp2 has been fuzzed for years and we have not. It is a static library inside CFNetwork.

Limits set by us at the start of every connection: header list 1 MiB, HPACK table 4 KiB, 100 streams,
no server push, window sizes that fit the reader, `nghttp2_option_set_max_continuations`,
`_max_settings`, `_max_outbound_ack` and `_glitch_rate_limit`. nghttp2's limit for RST_STREAM is documented
for servers only, so the client counts resets itself.

HTTP/2 is chosen by ALPN only, never over plain TCP.

### QUIC and HTTP/3 (N21, N22, ADR-536)

| Option | Licence | Version | Verdict |
|---|---|---|---|
| **ngtcp2 and nghttp3** | MIT | 1.27.1 (5fcdec94), 1.20.0 (e06a4e9d) | **Recommended.** The library itself needs no other library. Its ready-made helper for picotls includes `picotls/openssl.h` (`crypto/picotls/picotls.c` 36), so **we write the helper** on libcorecrypto in N21 |
| quiche | BSD-2-Clause | 0.30.2 | Rust and BoringSSL |
| MsQuic | MIT | 2.6.5 | Large, own threads, own TLS |
| lsquic | MIT | 4.14.0 | BoringSSL |
| Our own | BSD-2-Clause | — | Loss recovery and congestion control again; no |

HTTP/3 is last. A server is asked for it only after an `Alt-Svc` field (RFC 7838) or an HTTPS record (RFC
9460), and TCP stays the fallback. Neither is believed on its own: over `http` both are ignored; over `https` the
certificate must be valid for the **original** host, whatever name the alternative has (RFC 7838 2.1), and
QUIC goes through the same wrapper and the same three records (rule a). `Alt-Svc` is kept per origin, in memory, for at most 24 hours. H1 does not say in which loader HTTP/3 works; not measured.

### Proxies (N16, N18c, N27)

- **Explicit** (`connectionProxyDictionary`): for `http` the request goes to the proxy with the full address
  (N16). For `https`, `CONNECT` (N18c). Every other kind fails, see [settings](#settings).
- Answers to CONNECT (RFC 9112 6.3 rule 2, RFC 9110 9.3.6): only 2xx opens the tunnel, and length fields in it
  are ignored. Any other answer is **the proxy's**, not the site's. Its body, cookies and redirects are dropped
  and the task fails; 407 asks for a password for the proxy only.
- **System settings** come from SystemConfiguration. **Nobody provides them**: `configd` has no sources in
  its manifest, and there is no `SystemConfiguration.framework` (T). `CFNetworkCopySystemProxySettings`
  is absent until N27. Sessions connect directly, and the release notes say so. A machine that must use a
  proxy cannot be told so centrally.
- **PAC files** need a JavaScript engine. None is planned. Absent.
- SOCKS: after N27, if wanted.

### Cookies

N8 has the cookie class and private stores in memory. The rules are RFC 6265 with the measured limits.

- Cookies are sent and stored per host, not per port (R83 `other-host-other-port`), longest path first.
- `__Host-` and `__Secure-`: macOS does not enforce them (R82 `host-prefix-insecure`). **We enforce them** (D17,
  ADR-532). It is stricter, and we know of no program that needs the opposite.
- A cookie whose domain attribute does not match the host is **refused** (RFC 6265 5.3 step 6; R82 `storage-policy`
  `wrong-domain=0`).
- **Public suffixes (ADR-537, owner decision).** Without a list, a page on `a.co.uk` can set a cookie for all of
  `.co.uk`. The one list everybody uses is MPL-2.0, which our policy refuses.

| Option | Effect |
|---|---|
| A. Ship the list | Against `Tools/ci/licence-policy.txt`; needs an exception by the owner |
| B. Ask the DNS | No standard, slow, tells others what is visited |
| C. Our own list from the registries' own pages | Permitted; much work, never complete |
| **D. While there is no list, keep every accepted cookie for the exact host only**, also when the domain attribute is the host itself | **Recommended now.** Safe without a list, because we cannot know whether the host is a public suffix. Logins shared between `www.` and `shop.` of one site break |
| E. Refuse only one-label domains (`.com`) | Protects `.com`, not `.co.uk` or `.github.io`; false safety |

  D fails closed. It is a visible difference from macOS and is on the list. If the owner allows the MPL file as
  *data* in a separate package, D becomes "exact host only if the list is missing".

- Same-site attributes are stored and returned. Enforcing them needs to know the top page, which only
  a browser knows.

### Cache

N10 is memory only. Until N24 `diskCapacity` **reads back 0**, whatever was asked for, and asking for more is
logged once. So a program can see it, and nothing claims to be on disk.

- What is stored and how long follows RFC 9111; the measured cases are the test list. Items over 5 % of the
  capacity are not kept (R82 `cache-size`).
- Two measured habits of classic are **not** copied: a
  POST or DELETE answer given to a later GET (R83 `cache post-after`, `delete-after`), and a HEAD answered with
  a body (`head-after`). RFC 9111 4 allows a stored answer
  only if its method allows that use, and an answer to HEAD has no content (RFC 9110 9.3.2).
- Against poisoning: only complete, correctly framed responses are stored; the key includes the scheme; the
  fields named in `Vary` must match; an answer from a proxy to CONNECT, or from an `https` load with a trust
  exception by the program, is never stored; nor is a body that ended with the connection.
- A 2xx or 3xx answer to **any method that is not known to be safe** removes the stored answers of its address (RFC 9111
  4.4): POST, PUT, DELETE, PATCH and every method we do not know. Safe are GET, HEAD, OPTIONS and TRACE. An error
  answer removes nothing. Tested with each of these methods, an invented one, and a 2xx, 3xx, 4xx and 5xx answer.

### Shared stores and background sessions (N24, N25)

Cookies, caches and credentials that several programs share need a file with locks or a service. H1 says
that a background session works on behalf of a suspended program, so something else must run it (inference).

| Option | Verdict |
|---|---|
| Files that each program writes | Any program can damage or read another's cookies |
| **A per-user agent that owns the files** | **Recommended**, in its own design before N24 |

It needs per-user domains (launchd L3), named XPC services (L2b), a way to know the caller (libxpc has no public audit
token), a sandbox and a storage format (SQLite is not in the tree). **None of these is finished; nobody
provides the last three.** N24 and N25 cannot be scheduled. Credentials additionally need the keychain
(Security S9, a design only).

## Hostile servers and callers

Everything the network sends is parsed **inside the calling program**, not in a process of its own (ADR-539),
and we have no sandbox. A memory error in a parser is therefore a take-over of the
program. What limits the damage: parsers in plain C with checked lengths, `-fstack-protector-strong` and the
compiler's bounds checks (`-fbounds-safety`) where the stage-1 compiler has them (**not checked**), long
fuzzing before merge, and limits on every size.

Every check fails closed: no answer, a damaged state or a missing dependency is an error, never a success.

#### Limits

Every wait and buffer (rule d). The default resource timeout is 604,800 s (R82 `configuration`), so it protects nobody and
no row leans on it.

| Wait or buffer | Limit | Phase |
|---|---|---|
| Name look-up; TCP connect, all addresses together | 30 s; 60 s | N3, N4 |
| From the request sent to the end of the response head | 300 s in total, or the request's timeout if the program set a longer one (from N11), else -1001. It runs beside the timeout for silence. The default is 60 s, so any value over 300 s is the program's own choice | N5, N11 |
| Silence while reading or writing, streams | 60 s in N5; the request's timeout from N11 | N5, N11 |
| TLS or QUIC handshake; answer to CONNECT | 60 s each | N17, N18c, N21 |
| Sending blocked by an HTTP/2 or HTTP/3 window | at least 1 KiB of new window in every 60 s, else -1001 | N19, N22 |
| `Expect: 100-continue` | 5 s, then the body is sent | N11 |
| Closing, waiting for the peer | 5 s | N5, N18a |
| Challenge or redirect waiting for the delegate | no limit: the program's own code. The connection is closed after 60 s; a later answer opens a new one, and an accepted certificate holds there under the rule for exceptions in the TLS part | N11, N12; certificates N18a |
| Unused kept-alive connection | closed after 60 s without a request | N5, N11, N19, N22 |
| Number of unused kept-alive connections | 6 per origin and 64 per session (per process for streams); the one unused longest is closed first | N5, N11, N19, N22 |
| Head and trailers; one line; fields | 1 MiB; 64 KiB; 2,000 | N1 |
| Read ahead of a slow program, per task | 1 MiB, then reading stops | N5, N11 |
| Body for a completion handler | 1 GiB decoded (D18) | N11 |
| Body to a delegate or a file | none: nothing is kept | N11, N13 |
| Body of a 401 or a redirect that is skipped | 1 MiB, then the connection is closed | N11, N12 |
| Handshake message; tickets | 128 KiB; 4 per origin, 1,000 in all | N17 |
| WebSocket message, all frames together | 1 MiB or `maximumMessageSize` | N15 |
| `Alt-Svc` entries | 1,000 | N22 |

"Dribbling" bodies pass as on macOS (R83 `timeout-dribble`): a download may be slow for days, but it holds one connection and
no growing memory.

#### Threats

| Threat | Limit or rule | Phase | Test |
|---|---|---|---|
| Huge head | 1 MiB in total, 64 KiB for one line | N1 | one byte under and over |
| Many fields | 2,000 | N1 | 2,000 and 2,001 |
| 1xx answers without end | 20 per request | N5 | server sends 21 |
| Chunk extensions | skipped, line at most 4 KiB; a longer line is refused (-1017) | N1 | R83 case; endless line |
| Chunk size or length overflow | checked arithmetic; more than 16 hex digits is an error | N1 | 2^63, 2^64, 17 digits, sign, spaces |
| Trailers | same limits as the head; never merged into it | N1 | `Content-Length` in a trailer |
| Smuggling: length with chunked, two different lengths, D5, D13, D15 | -1005 as classic for the first, else -1017; connection closed | N1 | one case each, then a second request must use a new connection |
| Response splitting by leftovers | bytes after a response close the connection | N5 | two answers to one request |
| Request injection by a caller | CR, LF, NUL refused (D1) | N1, N7 | every byte 0 to 255 in each place |
| Decompression bomb | D9, output in steps of 64 KiB, reading stops while the program is behind | N5 | 1 GB of zeros |
| A response without end into a completion handler | D18 | N11 | one byte under and over; memory failure gives an error |
| Redirect loop | 20, then -1007 | N11 | R83 `loop` |
| Credentials to another origin | rule b: `Authorization` dropped always, `Cookie` field at another origin (D11). Other fields and a body that is sent again go to another `https` or same-scheme origin; fields as on macOS (R83 `cross-host-302`), bodies there as an assumption. The header says so | N11 | R83 `cross-host-302`, `cross-port-302`; 302 PUT, 307 and 308 to another origin |
| Body or fields in the clear after a redirect from https to http | D14 | N18a | on one host: 302 GET, 302 PUT, 307 and 308 POST, looking at every byte sent |
| `file:` or another scheme by redirect | -1102, -1002 | N11 | R83 cases |
| Referer from https to http | never sent (D14) | N18a | one case |
| Cookies for others | host check, ADR-537, 4096 bytes, 50 per host and 3,000 in all, oldest out first (RFC 6265 6.1) | N8 | flood, wrong domain, suffix |
| Cache poisoning | rules above | N10 | cut body, bad `Vary`, POST, PATCH, an unknown method |
| Endless password questions | D10 | N12 | R83 `basic-refused-always` |
| Digest: downgrade to Basic | Digest preferred whatever the order (measured); Basic over `http` only if the program answers | N6 | both orders |
| Proxy answers for the site | rules above | N16, N18c | 200 with body, 302, 407, `Set-Cookie` |
| Slow server | the [limits](#limits); a dribbled body passes, as measured | N5, N11 | R83 `timeout-*`; each wait in turn |
| Slow head | 300 s in total, or the program's longer timeout | N5, N11 | one byte per second, with a shorter limit set by the test; a longer timeout set by the program is obeyed |
| Many or old idle connections | the two limits on unused connections | N5, N11 | one origin more, one connection more, one second more |
| HTTP/2 rapid reset | more than 100 resets by the server in 10 s: connection closed, no automatic retry on it | N19 | flood |
| CONTINUATION, SETTINGS, PING floods | nghttp2's limits, set explicitly (RFC 9113 10.5) | N19 | one flood each |
| HPACK bomb | table 4 KiB, list 1 MiB counted after decoding | N19 | one small frame that expands |
| Zero or tiny windows | 1 KiB per 60 s | N19, N22 | never opens; opens by one byte every second |
| QPACK bomb, blocked streams | table 4 KiB, 16 blocked streams, list 1 MiB | N22 | as HPACK |
| QUIC: forged packets, version downgrade, amplification | RFC 9000 6, 7.3, 21; ngtcp2 | N21 | changed packets; version list |
| WebSocket message too large | the sum of all frames, checked before allocating; the 64-bit length is checked | N15 | 2^63; many small frames; masked frame from a server |
| Certificate chain or handshake message too long | 64 KiB, 10 certificates, before Security sees it; 128 KiB for a message | N17 | one more of each |
| Copied certificate without its key | rule a | N17, N18a, N21 | the four tests of the binding, also over QUIC |
| Old trust through a ticket or a live connection | the rules on resumption | N18a | exception, then a second task; ticket after expiry; other session, proxy or setting; answer to the challenge after 61 s with the same chain, another chain, another origin, and the same chain without its key; a download that runs past the hour |
| Body cut off over TLS | rule e, D19 | N18a | close with and without `close_notify`, for all three framings; the cut body is not in the cache |
| False alternative by `Alt-Svc` or HTTPS record | certificate for the original host, ignored over http | N22 | wrong certificate; `Alt-Svc` over http; QUIC with a copied certificate |
| Strange transfer codings | D15 | N1 | each form, with and without a length |
| Setting that is not obeyed | rule c | N11, N16 | header walk; SOCKS only, PAC only, unknown key: no connection is opened |
| Untrusted name in an error text | shown escaped | N11 | control characters in a reason phrase |

The numbers are **proposals of ours**; those marked R83, RFC or "measured" are not. Phases may correct them
with a reason.

## Exports and headers (ADR-538)

- `Docs/spec/CFNetwork-exports.md` (N2) lists all 951 names, each *built* or *absent*, with the phase or the reason.
  Two more names exist only in the SDK's list (R80 `tbd-only`) and stand apart. The list comes from 26.3 and
  is corrected at the first 26.5 run.
- `Tools/ci/exports.sh` already compares such a list with a library, but it is written for CoreFoundation.
  N2 makes the framework an argument. It fails for: a built name that is missing, an exported name that is not *built*,
  a total other than 951, and a library that is not there. `foundation-exports.sh` passes when no
  library was built; ours must not.
- N7 extends `foundation-exports.sh` by the 106 re-exports: each is in Foundation's list only when CFNetwork exports it.
- An absent name is not exported and **its declaration is not in the installed headers**. No function returns
  success or an empty value because its part is missing.

| Group | Names | Phase |
|---|---|---|
| `CFHTTPMessage.h` | 31 | N2; `CFHTTPMessageAddAuthentication` N6 |
| `CFNetworkErrors.h` | 10 | N3 |
| `CFSocketStream.h` | 33 | N3; TLS properties N18b; SOCKS absent; Bonjour N26 |
| `CFHost.h` | 14 | N4 |
| `CFHTTPStream.h` | 13 | N5 |
| `CFHTTPAuthentication.h` | 16 | N6 |
| `CFProxySupport.h` | 45 | N16 in part, N27 |
| `CFNetServices.h` | 38 | N26 |
| `CFFTPStream.h` | 24 | not planned; open question 9 |
| `CFNetDiagnostics.h` | 5 | not planned |
| C names in Foundation's headers | 44 | with their class, N7 to N15, N26 |
| Objective-C names in public headers | 62 | N7 to N15, N26 |
| C names in no public header | 578 | absent, except the six CoreFoundation calls |
| Objective-C names in no public header | 38 | absent |

The C groups add up to 273 and 851, the total to 951. The number of a header counts its own exported names;
one that several headers mention counts for the first. A private name is added
only when published source shows what it must do, as for the six. **610 private names stay absent
unless such a source appears**, so parity by name count stays near one third.

## Licences

| Part | Licence | Phase |
|---|---|---|
| Our code | BSD-2-Clause | all |
| zlib, in the tree | Zlib | N5 |
| picotls core | MIT in the file headers and README, no LICENSE file; checked per file | N17 |
| nghttp2 1.72.0 | MIT | N19 |
| brotli 1.2.1 (db24a98a), decoder only | MIT | N20 |
| ngtcp2 1.27.1, nghttp3 1.20.0 | MIT | N21, N22 |
| sfparse, a submodule of nghttp3 (`lib/sfparse`, 4b313cfd), with a pin of its own | MIT | N22 |

All are on the allowed list in `Tools/ci/licence-policy.txt`. Each vendored tree gets a manifest, `PROVENANCE`, the pin and
fingerprints in `Tools/ci/vendored-licenses.txt`. Versions were looked up on 30 and 31 December 2026 and are
looked at again when the phase starts.

**Not used:** the Public Suffix List (MPL-2.0). Apple's published CFNetwork ends at 129.20 of 2005 (APSL-2.0): it
predates every class here, and the request is for a design of our own. FoundationNetworking of Swift uses libcurl
and has another structure; not used.

## Dependencies

| Needed | For | State (T, 30 December 2026) |
|---|---|---|
| CoreFoundation: streams, run loop, sockets, URL, data, errors | N2 to N6 | built, experimental |
| libdispatch | N3 on | built, experimental |
| libcorecrypto | N6 (MD5), N17 | built |
| libz | N5 | built |
| 127.0.0.1 on `lo0` | boot tests from N3 | the kernel has the interface; **no program gives it an address**. The test program does (root) |
| `getaddrinfo` for numeric addresses and `/etc/hosts` | N3, N4 | `libsystem_info` has the file module; the test image has no `/etc/hosts`; untested |
| DNS | real host names | client built; **the daemon mDNSResponder has no sources in its manifest**; launchd L6 names it |
| An address on `en0` | any other machine | **nobody**: no DHCP, `network_cmds` and `configd` incomplete |
| Foundation F1b: collections, data | N7 on | in work, not on main |
| F2: notifications, key-value observing | N8 (its notification), N11 (`NSURLSessionTask`, progress) | not started |
| F3: `NSDate` | N8, N10, `earliestBeginDate` in N11 | not started |
| F4: `NSURL`, files, streams | N7 on | not started |
| F5: archiving | `NSSecureCoding` of requests and responses | not started; those methods are absent and listed until then |
| F6: `NSOperationQueue`, `NSProgress`, `NSRunLoop` | N11 on | not started |
| Security S3, S5c | N18a | design; S5c is the client and needs S4a to S4c, S5a (protocol) and S5b (limits), those launchd L2a, libxpc and a decision on the sandbox |
| Security S6 | public sites | design; no source of roots chosen |
| Security S7 | client certificates | design; absent until then |
| launchd L2b, L3, audit token, sandbox, storage | N24, N25 | L2a in work; the last three nobody |
| SystemConfiguration, configd | N27 | nobody |

**Sockets or Network.framework?** macOS links Network. We have none, and it would be a second large
project. CFNetwork uses BSD sockets through dispatch sources. If a Network.framework is built later, the TLS
and QUIC libraries move below both. Nothing public depends on the choice.

## Phases

One pull request each. Every phase builds, passes the gates and boots on both architectures alone.
"Startable" means that everything it needs is on main **today**.

| Phase | Gives | Needs | Startable | Stays absent |
|---|---|---|---|---|
| **N1** HTTP/1 core | Static library: heads, fields, framing, limits; fuzzers; directory and layout entry | — | **yes** | everything public |
| **N2** Messages | The framework, `CFHTTPMessage`, headers, list and gate | N1 | after N1 | loading |
| **N3** Socket streams | The three socket and error functions for CoreFoundation, RFC 8305, CFNetwork's errors | N2, the permanent check in CoreFoundation (on main, C1) | after N2 | TLS, SOCKS (setting them returns false) |
| **N4** Host look-up | `CFHost` | N3 | after N3 | reachability; names need a DNS daemon |
| **N5** HTTP stream | `CFReadStreamCreateForHTTPRequest`, connection reuse; http only | N3 | after N3 | https: error |
| **N6** Login, C part | `CFHTTPAuthentication`: Basic, Digest | N5 | after N5 | NTLM, Negotiate: reported as unsupported, as Bearer is on macOS |
| **N7** Requests and responses | `NSURLRequest`, `NSMutableURLRequest`, `NSURLResponse`, `NSHTTPURLResponse`, `NSCachedURLResponse`; links with Foundation both ways, re-export key in the forge | N2, F1b, F4 (`NSURL`) | no | archiving |
| **N8** Cookies | `NSHTTPCookie`, private `NSHTTPCookieStorage` | N7, F2, F3 | no | the shared store |
| **N9** Credentials | `NSURLCredential`, `NSURLProtectionSpace`, `NSURLAuthenticationChallenge`, private store in memory | N7, F2 | no | shared and permanent storage; client identities |
| **N10** Memory cache | `NSURLCache` | N7, F3 | no | disk, shared cache |
| **N11** Sessions | `NSURLSession`, its configuration, data tasks, delegate and handlers, redirects, errors, timeouts, `waitsForConnectivity`, the table of settings | N5, N7, F2, F6 | no | https, http/2; `earliestBeginDate` fails by name until F3 is on main |
| **N12** Sessions with state | Cookies, cache and login connected to the loader | N6, N8 to N11 | no | shared stores |
| **N13** Up and down | Upload, download with resume, metrics | N12, F4 (files) | no | background |
| **N14a** Custom protocols | `NSURLProtocol` | N12 | no | — |
| **N14b** Older loaders | `NSURLConnection`, `NSURLDownload` | N13, N14a | no | — |
| **N14c** Raw and by URL | `NSURLSessionStreamTask`; the three URL functions CoreFoundation looks for; `NSURLHandle` in Foundation | N13 | no | TLS on a stream task until N18b |
| **N15** WebSocket | `ws` tasks and messages | N12 | no | compression of messages, at first |
| **N16** Explicit proxy | http through a named proxy, 407 | N12 | no | system settings, PAC |
| **N17** TLS engine | picotls core, binding to libcorecrypto, wrapper, vectors, fuzzers; not reachable from any program | libcorecrypto | **yes**, after ADR-533 | certificates: the test supplies the check |
| **N18a** https | TLS in the loader, trust by Security, trust challenge, resumption, closing | N12, N17, Security S3 and S5c | no | TLS 1.2, client certificates; public sites before S6 |
| **N18b** TLS on streams | The stream properties, `CFReadStream` over https, `wss`, stream tasks | N14c, N15, N18a | no | — |
| **N18c** CONNECT | https through a named proxy | N16, N18a | no | — |
| **N18d** ATS | Measurement, then the rules for programs with a bundle | N18a, a measurement on the Mac | no | — |
| **N19** HTTP/2 | nghttp2, limits, ALPN | N18a | no | push, priorities by the program |
| **N20** Brotli | `br` decoder | N18a | no | — |
| **N21** QUIC | ngtcp2 on UDP sockets, **our own crypto helper** on libcorecrypto, the wrapper of N17; host tests; not reachable | N17 | after N17 | HTTP/3 |
| **N22** HTTP/3 | nghttp3, sfparse, `Alt-Svc` with the check of the original host | N19, N21 | no | HTTPS records before a DNS daemon |
| **N23** Modern loader | `usesClassicLoadingMode = NO` | N19, new measurements | no | — |
| **N24** Shared stores | Agent, files, shared objects | own design; see above | no | permanent credentials before Security S9 |
| **N25** Background sessions | The agent loads | N24 | no | — |
| **N26** Bonjour | `NSNetService`, its browser, `CFNetServices`, `NSHost` | F2, F6, N7, the mDNSResponder daemon | no | — |
| **N27** System proxies | `CFNetworkCopySystemProxySettings` and use of it | configd, SystemConfiguration.framework | no | PAC |
| **N28** TLS 1.2 | A client for ECDHE with AEAD ciphers only, under rule a | N18a, a count of servers that need it, a design of its own | no | everything older |
| **N29** HSTS | RFC 6797 | N18a; N24 to keep it on disk; a measurement | no | a list shipped with the system |

Going back is a revert of one pull request in each case. N7 and N18a are the two that change
other parts: N7 Foundation's link, N18a what `https` means.

**N11 is the largest.** If it does not fit one review it is cut into N11a, sessions with completion
handlers and errors, where a delegate that asks for redirects or data makes session creation fail visibly; and
N11b, the delegate. Redirects are in N11a, because delivering a 302 as the answer would be wrong.

**Shortest way to something useful:** N1, N2, N3, N5 give plain http for C programs. They wait
only for the small patch in CoreFoundation. The shortest way to `https` runs through F1b, F2, F3, F4, F6 and Security S3 and S5c; none is
finished, so no date can be given.

### Could a phase mislead a program?

| Phase | Wrong belief | Answer |
|---|---|---|
| N3, N5 | "I asked for TLS and got a stream" | Setting it returns false, opening an https request fails |
| N8 to N12 | "My cookies are kept" | There is no shared store to ask for; private ones are documented as memory |
| N9 | "The password is stored for good" | **Question 13.** Recommended: the store refuses a credential with permanent persistence; it stays unset, which reading back shows, and an error is logged |
| N11 | "HTTP/3 or the modern loader is on" | The task fails with the name of the setting |
| N18a before S8 | "The certificate is not revoked" | **Remains.** Security's own table names it, with the missing distrust list and pinning; repeated in our release notes |
| N18a before N18d | "http is blocked for my bundle" | **Remains** until measured; release notes |
| before N29 | "This host is https only" | **Remains**; release notes |
| N10 | "My cache is on disk" | `diskCapacity` reads back 0 |

## Tests

| Kind | What | Where it runs |
|---|---|---|
| Hostile server | One C program on 127.0.0.1 that plays scripts byte by byte: the R83 cases, the threat table, cuts and pauses at every byte | host suites, image, Mac |
| Comparison | One source, built against Apple's framework and ours, output compared line by line. R81 to R83 are that source. Each accepted difference is a line in a list; an unlisted one fails, and so does a listed one that no longer appears | by hand on a Mac: Apple's side is recorded once as a file; CI compares the image's output with that file |
| Host suites | N1, N17, the HTTP/2 and QUIC glue, cookie and cache rules as far as they are plain C: `Tests/host/cfnetwork_*` with `run.sh` and `test.toml` | `corecrypto.yml` matrix: Linux x86_64 (clang, gcc), Linux arm64, macOS arm64. The new names must be added to `run-host-suites.sh` and to the `only` list of the Mac lane, and the paths of CFNetwork, picotls, nghttp2 and the others to **both** `paths` filters (push and pull request), or the workflow silently does not run. N1 does this first |
| Fuzzing | libFuzzer with ASan and UBSan for **every** parser: head, chunks, fields, cookies, dates, authentication fields, cache fields, `Alt-Svc`, WebSocket frames, TLS messages, HTTP/2 and QUIC input. **24 hours without a finding before merge**, recorded; 60 s per push; nightly | as `apfs.yml` and its 60 s step do. A run without the libFuzzer runtime fails, it is not a skip |
| Differential | N1 against a second, slow parser written from the RFC's grammar, in C and in the test tree only (ADR-1050) | host suites |
| TLS | RFC 8448 traces, Wycheproof-style edge cases of our own, a real server: `openssl s_server` from the CI image, as a test tool only | host suites on Linux |
| Interop | HTTP/2 and HTTP/3 against a second implementation in CI as a test tool, never shipped; which one is chosen in N19 | Linux |
| Threads | Cancel, invalidate and release at every step on several threads, with TSan | host suites for the C core; the Objective-C part needs a TSan run on a Mac against our library, **not known to work** |
| Memory | Every allocation fails in turn; leaks | host suites; image |
| Boot | `Tests/images/userland/cfnetwork*.m`: server and client in one image, both architectures | `smoke-userland.sh` in Linux CI only, under QEMU |
| Absence | Every absent name is not exported and not in a header | the gate |

Boot tests do not run on a Mac. A change that only the image can prove is therefore proven after the push, and the pull
request says so.

## Speed

**No baseline exists.** None was measured and none is invented here. Each phase begins with the measurement
on the Mac, the same source against Apple's framework, the server in another process on 127.0.0.1, median of
at least 30 runs with the spread.

| What | Unit | Goal against Apple on the same Mac | Phase |
|---|---|---|---|
| Read a head of 10 and of 100 fields | ns, and bytes per cycle | not slower | N2 |
| 1,000 small GETs, one connection, in turn | µs each | not slower | N5, N11 |
| 1,000 small GETs, 6 connections | requests per s | not slower | N11 |
| 1 GB body, length and chunked | MB per s | not slower | N5, N11 |
| 1 GB of gzip | MB per s | recorded; time is zlib's | N5 |
| 10,000 cookies, 1,000 look-ups | µs each | not slower | N8 |
| Full TLS handshake without trust | µs | recorded; Apple's cannot be separated from trust | N17 |
| Memory for an idle session and for each connection | KB | not larger | N11 |

Running our library on a Mac needs it built for macOS; if that is not possible, the C core is compared alone and
the rest waits for real hardware. An emulator gives instruction counts, not times.

## Failure modes

| Failure | Effect | Handling |
|---|---|---|
| CFNetwork cannot be loaded | Foundation cannot start from N7 on, as on macOS | the image test loads both |
| No DNS daemon | names fail | -1003, at once, never a guess |
| trustd absent | no `https` | -1202 with the reason; no exception |
| No random numbers | no TLS | the handshake does not start |
| Out of memory in a load | that task ends | error; the session lives |
| Wrong clock | certificates and caches wrong | cache treats a negative age as stale |
| Process forks | child has connections it must not use | sessions in the child fail; assumption, measured before N11 |

## Riskiest assumption to prove first

That symbol by symbol re-export from Foundation works with our linker, loader and both link directions.
If it does not, Mac programs do not find `NSURLSession`, whatever the loader can do. It can be tried before N7 with two
small libraries and dyld in the image, and should be.

Second: that picotls with our cryptography is complete enough for real servers. N17 shows it without touching any program.

## Open points

Decided by the owner on 2026-12-31: 1, 2, 3, 4, 6, 12 and 14. The others wait for an answer.

1. **Refuse what classic lets through** (D1 to D19): yes, all but D16 (ADR-532).
2. **TLS protocol**: picotls with our cryptography, core files only (ADR-533).
3. **TLS 1.2**: left out at first; decided again after counting servers (N28).
4. **Settings we cannot honour** fail the task with an error that names the setting (ADR-531).
   `waitsForConnectivity` is not one of them: it works from N11 on. Cellular, expensive or constrained access set
   to NO still fail **every** task of such a session or request.
5. **Public suffixes**: exact host only, or an exception for the MPL list as separate data? Recommended:
   exact host now, and look at the exception, because shared logins matter to users.
6. **`__Host-` and `__Secure-`**: enforced (D17, ADR-532).
7. **Limits** in D8, D9, D10, D18 and the limits table, among them 1 GiB for a completion handler. Recommended: as proposed, correct with experience.
8. **N18a before Security S6 and S8**: ship `https` that reaches only servers whose anchor the program supplies? Recommended: yes; it
   is honest and lets N18a to N22 be tested.
9. **FTP and network diagnostics**: leave out? Recommended: yes; both are old, and neither is measured.
10. **POST and DELETE answers from the cache**: do not copy? Recommended: do not copy.
11. **Who builds** the DNS daemon, address configuration and `configd`? Without them CFNetwork talks to itself. Recommended: a
    network stage of its own, before N18a.
12. **Chunk extensions** (D16): skipped within the line limit (ADR-532).
13. **Permanent credentials** without a keychain: refuse visibly, or keep them for the session with a log line? Recommended:
    refuse, because a password that seems saved and is not is a wrong promise.
14. **The CoreFoundation patch** (the permanent check for a missing CFNetwork): a small pull request of its own by
    the Foundation work, after its current phase and before N3 (ADR-530).

Still to measure, none needing a decision:

15. Everything again on 26.5, and on an Intel Mac for x86_64.
16. The links of Network and `libnetwork` (L1) as a probe.
17. Finished TLS connections, HTTP/2 and HTTP/3 with a server identity made without the keychain; ATS; proxies on 127.0.0.1.
18. Whether a cookie store keeps a cookie for a public suffix, and with which list.
19. Why the modern loader did not use the cache; whether it ends password repeats at all.
20. Behaviour after `fork`.
21. HSTS, https to http redirects, and any redirect that resends a body to another host (302 PUT, 307, 308).
