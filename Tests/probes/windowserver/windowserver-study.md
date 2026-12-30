<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# How the macOS window system behaves

Input for the GRAPHYX window server (DESIGN.md sections 3 to 5,
`Docs/design/archive/07-graphics.md`). Everything here was observed from outside:
public APIs, launchd's configuration files, linked-library lists, exported names and
class names. Nothing was disassembled, decompiled or debugged.

**Scope of the evidence.** One Mac: MacBook Air `Mac16,12`, Apple M4, macOS 26.6.2
(25G83), one built-in 60 Hz display at 2x, on battery, native arm64. The project's
target is 26.5, so the results files say `macos.target-match: no`. Nothing here settles
a 26.5 or an x86_64 claim.

## How to read this

Evidence is a results file and a line number. The files are in `Tests/probes/results/`:

| Name | File | What it holds |
|---|---|---|
| A | `20261229T174502Z-Mac16,12-25G83-disk.txt` | all eight probes, unattended |
| B | `20261229T181039Z-Mac16,12-25G83-disk.txt` | `events`, unattended, final source |
| C | `20261229T180538Z-Mac16,12-25G83-disk.txt` | `events` with a person, steps 1 to 4 usable |
| D | `20261229T181144Z-Mac16,12-25G83-disk.txt` | `events` with a person, steps 5 to 10 |

The `events` source changed after A and C were made: step counters now restart at each
step, prompts are clearer and long runs are shortened. In C the scroll step ended early
because of the old counters, and its steps after `drag` are not used here.

How sure:

- **High**: read directly, or seen the same way in every run.
- **Medium**: seen directly but only once, in one setting, or through an API that may
  summarise.
- **Low**: seen, but a different cause is plausible.

The probe is `windowserver/<name>`, and the check name is the first word of the line.

## The findings that matter most for our design

1. Window changes are **transactional**. A change made by a program reaches the server
   when the run-loop turn ends, not when the call returns. (3.2)
2. The server keeps **one front-to-back order and a separate level**. Changing a level
   and back does not lose a window's place. (3.4)
3. A window belongs to the **process's connection**, not to the program's good health. It
   goes within about 10 ms of death or `exec`, and stays, unchanged, for a program that is
   stopped or busy. (7.1, 7.2)
4. Input for a busy program is **queued with its original time** and handed over later;
   pointer movement is merged, clicks are not. (5.7)
5. A commit reaches the glass **one to two refreshes later**: 17 to 34 ms at 60 Hz. (8.3)
6. The `WindowServer` program is a **small shell around SkyLight**, and much of the public
   CoreGraphics window, event and display API is re-exported from SkyLight. (1.3, 2.2)

---

# Part 1. Facts

## 1. Structure (`structure`)

| # | Finding | Evidence | Sure | For our design |
|---|---|---|---|---|
| 1.1 | WindowServer is `SkyLight.framework/Versions/A/Resources/WindowServer`, root-owned, mode 0755, not setuid. It runs as `_windowserver` (uid 88), real uid 0, one process, child of launchd. | A:24-26 | High | Run ours as its own unprivileged account. launchd starts it; no setuid file is needed. |
| 1.2 | launchd job `com.apple.WindowServer`: argument `-daemon`, spawn type `Interactive`, and a private `_Conclave` key. No `KeepAlive`, `RunAtLoad` or `UserName` key is in the file. | A:27-31 | High | The file does not say what starts it, restarts it or sets its user (see Q1). Ours should say so openly in its plist. |
| 1.3 | The arm64 file is 92,576 bytes and links two libraries: SkyLight and libSystem. | A:51-54 | High | Put the server's code in the SkyLight framework and keep `Services/WindowServer` a thin `main`. |
| 1.4 | The job owns ten Mach services: `com.apple.windowserver`, `.windowserver.active`, `.windowserver.watchdog`, `com.apple.CARenderServer`, `com.apple.CoreDisplay.master`, `com.apple.CoreDisplay.Notification`, `com.apple.VirtualDisplay`, `com.apple.SpatialConnect.host`, `com.apple.iohideventsystem`, `com.apple.backboard.hid-services.xpc`. | A:32-41 | High | One process owns windows, layer rendering, displays and HID events. Ours can too. Give rendering, displays, input and the watchdog separate ports. |
| 1.5 | Seven of the ten have `HideUntilCheckIn`. | A:32-41 | High | Clients should not find a port before the server is ready to answer on it. |
| 1.6 | Dock and WindowManager are separate jobs with their own services. | A:46-49 | High | Keep the Dock and window-tiling policy out of the server. |
| 1.7 | Linked libraries: WindowServer 2, SkyLight 56, QuartzCore 28, CoreGraphics 26, AppKit 97, IOSurface 6. The full lists are the `link` lines. | A:54, 113, 144, 173, 273, 282 | High | A size check for our own dependency graph. |
| 1.8 | CoreGraphics links SkyLight **upward** (the linker's mark for a dependency cycle), and AppKit links SkyLight directly. SkyLight links IOMobileFramebuffer, CoreDisplay and BackBoardServices. | A:147, 201, 61, 65, 72 | High | Our SkyLight and CoreGraphics will need the same upward link, so the build must allow it. |
| 1.9 | None of the five framework binaries is a file on disk; they come from the shared cache. | A:55 and the other `image` lines | High | None. |

## 2. Interface (`interface`)

Counts are entries in each library's export list. They match `xcrun dyld_info -exports`
(2579 and 5461), run separately.

| Library | C | C++ | Objective-C | Swift | Total | In public headers | Evidence |
|---|---|---|---|---|---|---|---|
| SkyLight | 2113 | 0 | 274 | 192 | 2579 | 0 | A:2865-2869 |
| CoreGraphics | 4417 | 64 | 16 | 964 | 5461 | 862, all C | A:8583-8587 |

Every name is on its own `export` line, marked `public=own` or `public=no`. "Public"
means the name appears, outside comments, in a header of the 26.5 SDK. That test cannot
judge Swift or C++ names, whose exported spelling never appears in a header, so `no` for
those means "not checked".

| # | Finding | Evidence | Sure | For our design |
|---|---|---|---|---|
| 2.1 | SkyLight has no name in any public header. Its C names are mostly `SLS` (1580) and `SL` (391). | A:2865, 2870-2872 | High | All of SkyLight is private interface. Implement names only as real apps are seen to need them. |
| 2.2 | 1112 CoreGraphics names are re-exports of SkyLight names, 191 of them public. `CGWindowListCopyWindowInfo` is `SLWindowListCopyWindowInfo`, `CGEventTapCreate` is `SLEventTapCreate`, and `CGSNewWindow` is `SLSNewWindow`. | A:8589, 7843, 5204, 7301; the 191 is a count of `export` lines | High | Write window, event and display calls once in SkyLight and re-export them from CoreGraphics under the `CG` and `CGS` names. |
| 2.3 | CoreGraphics exports 928 `CGS` names, none public. | A:8604 | High | The compatibility set to measure against apps (07-graphics, "Private SPI"). |
| 2.4 | Objective-C classes registered: SkyLight 243 (13 with Swift names), CoreGraphics 79. | A:3121, 8688 | High | SkyLight is not a C-only library. |

## 3. Windows (`windows`)

| # | Finding | Evidence | Sure | For our design |
|---|---|---|---|---|
| 3.1 | A window made with `defer:NO` has a server number at once; with `defer:YES` only when first ordered in. Later windows got higher numbers and none was reused. | A:8691-8694, 8714 | High (reuse: Medium) | Numbers are given by the server. Do not reuse them quickly. |
| 3.2 | **After `orderFront:` or a move returns, the server still has the old state.** It has the new one after the run loop turns. | A:8696-8697, 8769-8770 | High | Collect window changes on the client and send them as one commit at the end of the turn, together with layer changes. |
| 3.3 | A window that exists but was never shown has empty bounds at the server and no "on screen" key at all. Ordered-out and minimised windows keep their bounds. | A:8695, 8710, 8823 | High | "Exists" and "on screen" are separate states. |
| 3.4 | Level sorts first; within a level a remembered order applies. A window raised to floating and returned to normal went back below a window that had been brought forward meanwhile. | A:8720-8726 | High | Sort by (level, order stamp). A level change must not touch the stamp. |
| 3.5 | In the same turn, the client's own order list can differ from the server's final order. | A:8722, 8726, 8729-8730 | High | The server's order is the truth. Any client copy is a prediction. |
| 3.6 | Child windows move, reorder and hide with their parent. | A:8728-8732 | High | Decide whether groups live in the server. If AppKit does it, the moves must be in one commit. |
| 3.7 | Named levels: desktop -2147483623, normal 0, floating 3, modal 8, dock 20, main menu 24, status 25, pop-up 101, dragging 500, screen saver 1000, cursor 2147483630. | A:8733-8753 | High | Apps rely on these numbers, so use the same ones. |
| 3.8 | An ordinary program could set any 32-bit level, even above the cursor level; the server reported it back unchanged. | A:8754-8763 | High for the number; the picture was not checked | Limiting levels would be our policy. It would differ from macOS. |
| 3.9 | AppKit's origin is bottom-left and the server's is top-left: `server y = screen height - y - height`. Both use points. | A:8766-8767 | High | Keep one global top-left space in the server. Flip only in AppKit. |
| 3.10 | A 300x150 point window is 600x300 pixels at 2x. | A:8768 | High | Points on the wire, pixels only in buffers. |
| 3.11 | Fractions do not survive `setFrame:`: origin 100.5 became 100; width 300.25 and 300.5 became 301. This holds although half a point is a whole pixel here. | A:8771-8778 | High | Whole points at the AppKit layer. The server's own limit is unknown. |
| 3.12 | Sizes 0x0, 1x1 and 20000x20000 and positions 100,000 points away were all accepted, and still reported "on screen". | A:8779-8792 | High | "On screen" means ordered in, not visible. The server must survive such sizes without a matching buffer. |
| 3.13 | A titled window is kept below the menu bar (server y at least 39 here). Minimum and maximum sizes do not limit sizes set by the program. The title bar is 32 points. | A:8795-8798 | High | These are AppKit rules, not server rules. |
| 3.14 | Opacity is limited to 0..1 at the server, while the client still reads back 1.5 or -1. A window at opacity 0 is still "on screen". | A:8800-8805 | High | Clamp in the server; leave the client's value alone. |
| 3.15 | A shadow changes nothing in the reported bounds. | A:8807-8808 | High | Draw shadows in the server, outside the window's bounds. |
| 3.16 | A window fully covered by an opaque one of ours was told it was hidden after 18 ms (one try). Making the cover slightly transparent told it that it was visible again. The window list still said "on screen". | A:8811-8813 | High | The server must work out cover from opaque regions and tell clients, so they can stop drawing. |
| 3.17 | Minimising: `WillMiniaturize` at about 5 ms, `DidMiniaturize` at about 560 ms. The window stays in the server with its bounds, but is not on screen. | A:8815-8823 | Medium | Keep the window and its buffer; hide it. |
| 3.18 | Full screen keeps the same window number and level 0. `WillEnter` at about 32 ms, already the new size at 36 ms, `DidEnter` at about 570 ms. The frame is 1710x1073, below the camera housing. | A:8835-8857 | Medium | The app lays out once, at the final size, early. The server animates between two pictures. |
| 3.19 | Window-list keys for our own window: alpha, bounds, on-screen, layer, memory usage, name, number, owner name, owner process, sharing state, store type. The on-screen key is absent when false. | A:8698-8708, 8710 | High | The list our version must return, including leaving that key out. |
| 3.20 | `kCGWindowMemoryUsage` was 2368 for every window, from 0x0 to 20000x20000 points. | A:8785-8792 | High | It does not measure pixels. Do not use it as a measurement. |
| 3.21 | Our window has sharing state 1 when its owner asks, and 0 when another process without screen-recording permission asks. | A:8697, 9010 | Medium | The answer may depend on who asks. Design such queries with a caller check. |

## 4. Drawing (`drawing`)

| # | Finding | Evidence | Sure | For our design |
|---|---|---|---|---|
| 4.1 | A surface is shared by sending a Mach port. Both sides see the same ID and the same bytes, at different addresses. | A:8864-8866, 8871 | High | The model planned in 07-graphics: pixels in shared memory, a port in the message. |
| 4.2 | Looking up a surface by its number works only in a process that already has it. A never-shared surface was not found. | A:8867 | High | Numbers must grant nothing. Only a port gives access. |
| 4.3 | The change counter (seed) goes up on each write lock, not on a read lock, and is common to both processes. | A:8860-8862, 8868, 8871 | High | A cheap "has it changed" test for the server. |
| 4.4 | `IOSurfaceLock` does **not** keep another process out: it returned at once while the other side held a write lock. | A:8872 | High | It is no guard against tearing. Use several buffers and explicit fences. |
| 4.5 | A surface outlives its creator's last reference while another process holds it. | A:8873 | High | Supports the restart design: buffers survive in the kernel. |
| 4.6 | "In use" is visible across processes, and it cleared when the child exited without lowering its count. | A:8874-8875 | High | The kernel must drop a dead client's use counts. |
| 4.7 | "In use" was already 1 once a Mach port for the surface existed. | A:8863-8864 | Medium | Unclear whether the port or the use count did it, so 4.6 has two possible causes. |
| 4.8 | Default row length: IOSurface rounds up to 128 bytes, `CGBitmapContext` to 32. Memory comes in 16 KiB pages. | A:8876-8890 | High for these widths | Align default rows to 128. Never assume rows are tight. |
| 4.9 | Asking for a row length of 257 bytes was accepted as is. Limits: 16384x16384 pixels and 32768 bytes per row. | A:8890-8898 | High | Creating is lenient, so using a surface (GPU, display) must check again. |
| 4.10 | IOSurface keeps any pixel-format code, even a made-up one. CoreVideo refuses unknown ones, and also `RGBA`, `ARGB` and `ABGR`. | A:8899-8929 | High | The format is a label at the IOSurface layer. The server must check it. |
| 4.11 | CoreVideo made surfaces for `BGRA`, `l10r`, `R10k`, `w30r`, `b3a8`, `RGhA`, `RGfA`, `b64a`, the `L` formats, `2C08` and several YUV formats. The YUV 4:2:0 ones have two planes. | A:8903-8928 | High | The first format list to support. `BGRA` comes first. |
| 4.12 | A window's colour space is the screen's own profile, not a named standard one. | A:8931 | High | Each window has a colour space, and it follows the display. |
| 4.13 | The context given to `drawRect:` is **not** a bitmap: size 0x0, no colour space, scale 1. Asking for 24, 64 or 128-bit windows did not change that. | A:8930-8937 | High | Our AppKit must not promise bitmap access there. |
| 4.14 | The implicit CATransaction commit runs as a run-loop observer between orders 1,999,999 and 2,000,000, when the loop is about to sleep **and** when it exits. | A:8939-8940 | High | Copy this exactly. Apps place observers around order 2,000,000. |
| 4.15 | An explicit begin/commit commits at once if nothing was pending. If something was already changed implicitly, it waits for the end of the turn. | A:8941-8942 | High | Nested transactions join the outer one. |
| 4.16 | `flush` commits at once, except inside an open explicit transaction. | A:8943-8944 | High | Same. |
| 4.17 | Two changes in one turn cause one layout and one draw. | A:8946 | High | Merge changes. |
| 4.18 | On a thread without a run loop, the commit happened after the thread's code ended, on that thread. | A:8947 | High | A thread-exit hook is needed. |
| 4.19 | A layer reads back its final value at once. The completion block of a 0.25 s animation ran after 251 ms. | A:8948 | High | Final values live in the client; the animation is separate. |
| 4.20 | A surface used as layer contents was in use after the commit and free 23 ms after being replaced (one try). It stayed in use while its window was ordered out. | A:8950-8953 | High that it happens; Medium on who holds it | Tell clients when a buffer is free, about a frame after replacement. |

## 5. Events (`events`)

| # | Finding | Evidence | Sure | For our design |
|---|---|---|---|---|
| 5.1 | The path is application, then window, then view, all in the same turn. For a real click, a system-defined event of subtype 7 arrives first. | C:216-219; D:329-332 | High | The server delivers to the application. AppKit does the rest. |
| 5.2 | Exception: `mouseMoved:` and `mouseEntered:` reach a tracking-area owner **before** the application's `sendEvent:` sees the event. | C:42-44; D:240-242 | High | A detail for AppKit's event fetch. |
| 5.3 | A mouse event carries: time, window number, position in the window, click count, button, pressure, delta, event number and modifiers. The CGEvent inside also has the global position and the click state. | C:217, 646 | High | The minimum event record. |
| 5.4 | The click count comes with the event and goes 1, 2, 3, 4 for quick clicks in one place. | C:425, 469, 503, 533 | High | Count clicks before delivery, not in each view. |
| 5.5 | Pointer moves came every 8.1 ms (median of 594 gaps) on a 60 Hz display. Scroll events came about every 16.5 ms. | C, `mouseMoved` lines; D:42-57 | High for moves; Medium for scroll | Deliver input at the device's rate, not the display's. |
| 5.6 | Age on arrival, median: mouse 0.7 ms (68 events), keys 2.3 ms (26 events, worst 3.8 ms). | C and D, `age-ms` | High | A target for our input path. |
| 5.7 | **Program frozen for 12 s:** its clicks arrived afterwards with their original times (811 ms old) and correct click counts. Entered and exited events up to 4.9 s old were kept. Movement had been merged into a single event. | D:343-402 | High (one run) | Give each client a queue that merges moves but never drops clicks. Stamp events at the source. |
| 5.8 | Keys: `flagsChanged`, `keyDown`, `keyUp`, `flagsChanged`. If Shift goes up before b, the key-up says `b`, not `B`. | D:71-100 | High | Characters are worked out for each event from the modifiers at that time. |
| 5.9 | Holding a key gives repeated `keyDown` events marked as repeats: 500 ms, then about every 84 ms here. | D:103-138 | High; the numbers depend on user settings | Repeats are ordinary events with a flag. |
| 5.10 | A trackpad scroll has phases began (1) and changed (4) with precise deltas. A two-finger click also sends scroll events with may-begin (32) and cancelled (16). | D:42-57; C:653-656 | High | Send phases. Do not treat every scroll event as movement. |
| 5.11 | Activation: app will become active, window becomes main, window becomes key, app did become active. Deactivation: app will resign, window resigns key, window resigns main, app did resign. | A:9079-9083; D:301-312 | High | Keep this order. |
| 5.12 | Changing key window inside one app: old resigns key, new becomes key, old resigns main, new becomes main. | A:9086-9089 | High | Keep this order. |
| 5.12a | A window that is ordered out or closed resigns main first, then key: the reverse of 5.12. | A:9099-9100, 9123-9125; D:445-446 | High | Keep this order too. |
| 5.13 | `makeKeyAndOrderFront:` does not make a window key while its app is not active. | A:9075, 9084 | High | Focus is decided for the whole system, then inside the app. |
| 5.14 | A click that first has to make a window key asks the view `acceptsFirstMouse:`. When it says no, the view gets no `mouseDown:`. | A:9103-9109 | High for a self-made click | Not yet seen with a real click between apps (Q5). |
| 5.15 | Dragging the title bar: one `WillMove`, then `DidMove` about every 100 to 120 ms, each right after an AppKit event of subtype 4 (window moved). | D:173-221 | Medium | See guess G2. |
| 5.16 | Live resize runs its own loop: start, several resizes, end. The closing mouse-up never passes through `sendEvent:`. | D:244-262 | Medium | The client drives resizing, because it must redraw. |

## 6. Displays (`displays`)

| # | Finding | Evidence | Sure | For our design |
|---|---|---|---|---|
| 6.1 | One built-in display: 1710x1112 points, 3420x2224 pixels, 2x, 60 Hz, 291x189 mm, wide gamut, 24-bit. | A:8957-8958, 8968, 8974 | High | None. |
| 6.2 | 5 modes by default, 14 with the "show duplicates" option. A mode has a point size, a pixel size and a rate. The extra modes are 1x versions and other sizes. | A:8959-8973 | High | Model a mode as (points, pixels, rate). |
| 6.3 | The current mode's pixels (3420x2224) are more than the largest 1x mode (2560x1664). | A:8968, 8973 | High | The server draws at one size and the display path scales. Plan for that step. |
| 6.4 | `CGDisplayPixelsWide` returned 1710: points, not pixels. | A:8957 | High | Copy this, or old apps get sizes wrong. |
| 6.5 | Display link: 300 steps, median 16.666 ms, worst 16.797. The callback comes 0.04 ms (median) after the frame time, and the target time is one refresh later. | A:8977-8980 | High | The timing quality to aim for. |
| 6.6 | Asking for 30 per second gave 30. Asking for 24 also gave 30, the nearest rate that divides 60. | A:8982-8993 | High | Round to a divisor of the refresh rate. |
| 6.7 | A view's display link gives no ticks when its window is ordered out or off every display. | A:8994-8995 | High | Tie frame callbacks to visibility. |
| 6.8 | The older CVDisplayLink calls back about 24 ms before its output time. | A:8996-8999 | High | It aims about 1.5 refreshes ahead, which fits 8.3. |

## 7. Failure (`failure`, and `events` for the frozen window)

| # | Finding | Evidence | Sure | For our design |
|---|---|---|---|---|
| 7.1 | The window goes after `exit`, `_exit`, SIGTERM, SIGKILL, `abort` and a bad memory access alike. From SIGKILL to gone: median 4.2 ms, worst 9.9 ms (20 runs). | A:9002-9008 | High | Clean up when the client's port dies. No message from the client is needed. |
| 7.2 | A stopped program (SIGSTOP, 10 s) and a busy one (8 s) keep their windows, unchanged and on screen. Killing a stopped program removes its window in about 6 ms. | A:9010-9017 | High | Never block on a client, and never remove a window because its client is slow. |
| 7.3 | `exec` removes the window, although the process lives on under the same number. | A:9009 | High | Tie ownership to the connection, not the process number. |
| 7.4 | A move made just before the program went to sleep did not happen until its run loop ran. | A:9018-9019 | High | Follows from 3.2. Uncommitted work is lost if the program dies. |
| 7.5 | A program that exits leaves its use of a shared surface behind cleanly. | A:8875 | High | See 4.6. |

## 8. Speed (`speed`)

100 runs each, in milliseconds. "Call" is the client's own time. "Seen" is until the
server's description showed the change, starting from the call. It is found by asking
repeatedly, and one question costs about 0.11 ms (worst 25.9; A:9023).

### 8.1 Windows

| Action | Call: median / worst | Seen: median / worst | Evidence |
|---|---|---|---|
| Create, borderless | 4.28 / 6.95 | not measured | A:9024 |
| Create, titled | 6.87 / 38.86 | not measured | A:9031 |
| Show, borderless | 0.37 / 3.34 | 16.23 / 31.05 | A:9025, 9027 |
| Show, titled | 0.34 / 7.39 | 14.15 / 23.75 | A:9032, 9034 |
| Move | 0.45 / 5.62 | 6.93 / 17.30 | A:9038, 9040 |
| Resize with redraw | 0.74 / 0.94 | 8.11 / 38.87 | A:9041, 9043 |
| Close, borderless | 0.30 / 0.85 | 10.08 / 16.00 | A:9028, 9030 |
| Close, titled | 0.34 / 4.70 | 8.66 / 11.92 | A:9035, 9037 |

### 8.2 What the numbers mean

- Calls are cheap; the wait is for the server's next update. Most "seen" times are within
  one 16.7 ms refresh. **Sure: High** that it waits, **Medium** on why.
- The commit itself takes longer for a titled window (median 5.1 ms) than for a plain one
  (0.8 ms): A:9026, 9033. AppKit draws the title bar then.

### 8.3 From commit to the next frame

Measured with Metal's reported presentation time, starting at random moments within a
refresh.

| Path | Least | Median | Worst | Evidence |
|---|---|---|---|---|
| Inside a CATransaction | 17.1 | 25.4 | 33.8 | A:9044 |
| Direct present | 16.6 | 24.9 | 34.0 | A:9047 |

**Sure: High.** A frame is shown at the second refresh after it is committed. For our
design, one refresh to compose and one to show is the figure to match. Doing better needs
a later deadline inside the server.

### 8.4 Memory per window, in the client

Growth of the program's own footprint for each new window, in KiB.

| Window | Median | Worst | One full 2x buffer would be | Evidence |
|---|---|---|---|---|
| 400x300, nothing drawn | 32 | 96 | 1875 | A:9050 |
| 400x300, one colour | 544 | 592 | 1875 | A:9053 |
| 800x600, one colour | 1936 | 2032 | 7500 | A:9056 |
| 400x300, noise image | 5712 | 5792 | 1875 | A:9059 |
| 800x600, noise image | 22592 | 22976 | 7500 | A:9062 |

**Sure: High** for the client's side. The server's own memory could not be read without
root (Q3). For our design: a window with no content should cost almost nothing, so
allocate buffers only when something is drawn.

---

# Part 2. Guesses

These explain the facts but are not proven. None may become a spec claim as it stands.

| # | Guess | Based on | What would test it |
|---|---|---|---|
| G1 | The server's logic is inside SkyLight, and the same library serves both client and server. | 1.3, 1.8 | Not testable from outside. It does not matter for us. |
| G2 | During a title-bar drag the server (or something else outside the app) moves the window and tells the app about ten times a second. | 5.15; programmatic moves also produce that event about 100 ms later (A:9120) | Q4: drag a frozen window. |
| G3 | "Seen" times fall in steps because the server applies commits once per refresh. | 8.1 | Compare on a 120 Hz display. |
| G4 | `drawRect:` records commands that are drawn later. That would explain why one flat colour uses about a quarter of a full 2x buffer. | 4.13, 8.4 | Draw content of growing complexity and watch memory. |
| G5 | The noise window costs three buffers' worth because the recording keeps the source image, beside the drawn copy. The probe itself makes that image. | 8.4 | Draw noise without an image object. |
| G6 | Sharing state reads 0 from another process because of privacy rules. | 3.21 | Ask again with screen-recording permission. |
| G7 | CoreVideo pads widths to 16 pixels and rows to 64 bytes. | 4.11, one width only | More widths. |
| G8 | WindowServer starts as root and then changes to its own account. | 1.1 (real uid 0, effective 88) | Not testable without root. |

---

# Part 3. Open questions

Needs a permission, so skipped as asked:

- **Q1.** What starts WindowServer, and what happens when it dies? Its plist does not say,
  and it must not be stopped. So **nothing here supports or contradicts the restart
  design** in 07-graphics.
- **Q2.** Event taps and synthetic input for other programs. Input monitoring and event
  posting were both refused (C:24), and no prompt was triggered.
- **Q3.** WindowServer's own memory and CPU time per window. This needs root.

Needs you for a minute:

- **Q4.** Does the title bar of a frozen window still drag? No drag was made during the
  freeze (D:344). What does the pointer look like meanwhile?
- **Q5.** Does a real click on an inactive app's window reach its view? In D the app became
  active before the click (D:308-332), so this was not seen.
- **Q6.** Momentum scrolling after a flick. The events were counted (53) but only the first
  six were written out.

Needs other hardware or another version:

- **Q7.** Everything on 26.5, and natively on x86_64.
- **Q8.** 120 Hz and variable rate, several displays, mixed scales, mode changes and
  plugging displays in or out.
- **Q9.** Speed on mains power. All figures here were taken on battery.

Not settled by these probes:

- **Q10.** What is really on screen. No screenshots were allowed, so transparency, shadows,
  colour and very high levels were checked only through what the server reports.
- **Q11.** Where clicks go on transparent parts of a window.
- **Q12.** After the key window was ordered out, the app's other window did not become key
  (A:9099-9101). Whether that is normal is unknown.
- **Q13.** Whether deeper windows (64 and 128-bit) change the stored pixels.

---

# Part 4. Running it again

```
Tests/probes/run.sh --arch arm64 windowserver/structure windowserver/interface \
    windowserver/windows windowserver/drawing windowserver/displays \
    windowserver/failure windowserver/speed windowserver/events
```

With a person at the Mac: `WS_INTERACTIVE=1 Tests/probes/run.sh windowserver/events`, or
`WS_INTERACTIVE=rest` for steps 5 to 10.

- Windows flash on the screen for about a minute, and one goes full screen briefly.
- `failure` crashes its own child program on purpose, twice. macOS then writes crash
  reports named `windowserver-failure-*` to the user's `Library/Logs/DiagnosticReports`.
  Those can hold personal data: **do not send them**.
- The probes ask for no permission, change no setting and take no picture. Each window
  query names one window that the probes made.
- `run.sh` links only Foundation. The probes name their other frameworks in the object
  file (`ws.h`), so `run.sh` did not need to change.

The questions behind these probes are R18 to R25 in `Tests/probes/REQUESTS.md`. The claims
drawn from the answers are in `Docs/spec/windowserver.md`, and the design is
`Docs/design/WINDOWSERVER.md`.
