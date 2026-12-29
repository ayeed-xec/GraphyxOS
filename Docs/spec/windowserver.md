<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Graphics: the window server, as programs see it

What a macOS program can observe of the window system: windows, their order, surfaces,
commits, input, displays, and what happens when a program dies. `PrivateFrameworks/SkyLight`
and `Services/WindowServer` implement it (S22), with parts in CoreGraphics (S23),
CoreAnimation (S24) and AppKit (S25). The messages between a program and the server are
ours (ADR-07) and are not here; they are in
[the design](../design/WINDOWSERVER.md).

**These claims are from macOS 26.6.2, not from the target 26.5, and from one arm64 Mac.**
Each is `pending-probe` for 26.5 and for x86_64: the same check in the same probe settles
it. Implement them as they stand until such a run says otherwise.

## Sources

| Id | Source |
|---|---|
| O1 | probes `Tests/probes/windowserver/*`, macOS 26.6.2 (25G83), Mac16,12, `20261229T174502Z-Mac16,12-25G83-disk.txt` |
| O2 | `windowserver/events` alone, same Mac, `20261229T181039Z-Mac16,12-25G83-disk.txt` |
| O3 | `windowserver/events` with a person, steps 1 to 4, same Mac, `20261229T180538Z-Mac16,12-25G83-disk.txt` |
| O4 | `windowserver/events` with a person, steps 5 to 10, same Mac, `20261229T181144Z-Mac16,12-25G83-disk.txt` |
| D1 | public headers of the macOS 26.5 SDK: `NSEvent.h`, `CGWindowLevel.h`, `CGWindow.h`, HIToolbox `Events.h` |

A number after a source is a line of that file. "Once" marks a claim seen in a single try.
The study `Tests/probes/windowserver/windowserver-study.md` gives the reasoning, and
says which of these are sure.

## Behavior

### Processes and libraries

1. The server is one process, a child of launchd, with effective user `_windowserver` (88)
   and real user 0. Its file belongs to root, mode 0755, and is not setuid. (O1 24-26)
2. Its launchd job is `com.apple.WindowServer`, with the argument `-daemon` and process type
   `Interactive`. The file has no `KeepAlive`, `RunAtLoad` or `UserName`. (O1 27-31)
3. The program links SkyLight and libSystem and nothing else. (O1 51-54)
4. The job owns ten Mach services, among them `com.apple.windowserver.active`,
   `com.apple.CARenderServer` and `com.apple.iohideventsystem`. (O1 32-41)
5. Seven of them have `HideUntilCheckIn`. `com.apple.windowserver` itself,
   `com.apple.iohideventsystem` and `com.apple.backboard.hid-services.xpc` do not. (O1 32-41)
6. CoreGraphics links SkyLight upward and re-exports 1112 of its names, 191 of them public:
   `CGWindowListCopyWindowInfo` is `SLWindowListCopyWindowInfo`. (O1 147, 8589, 7843)

### Windows

7. The server numbers windows. With `defer:NO` a window has its number at once, with
   `defer:YES` when first ordered in. Later windows had higher numbers. (O1 8691-8694, 8714)
8. When `orderFront:` or a move returns, the server still describes the old state. It has
   the new one after the run loop has turned. (O1 8696-8697, 8769-8770)
9. Windows are in order of level, highest first, and within a level in a remembered order. A
   window raised to another level and put back keeps its remembered place. (O1 8720-8726)
10. Child windows move, are ordered and are hidden with their parent. (O1 8728-8732)
11. The named levels are those of the public headers: desktop -2147483623, normal 0,
    floating 3, modal panel 8, dock 20, main menu 24, status 25, pop-up menu 101,
    dragging 500, screen saver 1000, cursor 2147483630. (O1 8733-8753; D1)
12. A program may set any 32-bit level, also one above the cursor's. (O1 8754-8763)
13. Any size from 0x0 to at least 20000x20000 points and any position to at least 100,000
    points away is taken, and such a window still counts as on screen. (O1 8779-8792)
14. The server's places are in points with the origin at the top left of the main display and
    y downward. AppKit's y is `screen height - y - height`. (O1 8766-8768)
15. Opacity is limited to 0..1 at the server. The program reads back what it set. A window of
    opacity 0 is on screen. (O1 8800-8805)
16. A shadow does not change a window's reported bounds. (O1 8807-8808)
17. "On screen" means ordered in. A window never ordered in has empty bounds; one ordered
    out or minimised keeps its bounds. (O1 8695, 8710, 8823)
18. A window wholly covered by an opaque window is told that it is not visible. When the
    cover becomes a little transparent it is told that it is visible again. The window list
    does not change. Once. (O1 8811-8813)
19. The window list gives, for the caller's own window, the keys alpha, bounds, on-screen,
    layer, memory usage, name, number, owner name, owner process, sharing state and store
    type. The on-screen key is absent when it would be false. (O1 8698-8710)
20. `kCGWindowMemoryUsage` is 2368 for every window. (O1 8785-8792)
21. The sharing state of a window with AppKit's default reads 1 for its owner, and 0 when
    another program asks about such a window; that a missing permission is the cause is a
    guess. With `NSWindowSharingNone` it reads 0 for the owner too. (O1 8697, 8809, 9010)
22. Minimising posts will at about 5 ms and did at about 560 ms. The window keeps its number
    and bounds and is not on screen. Once. (O1 8815-8823)
23. Full screen keeps the number and level 0. The window has its final size 36 ms after
    the request, long before did-enter at about 570 ms. Once. (O1 8835-8857)
24. AppKit rounds places to whole points: origin 100.5 becomes 100, width 300.25 becomes 301.
    (O1 8771-8778)

### Surfaces and commits

25. A Mach port made from an IOSurface gives another process the same memory. (O1 8864-8871)
26. A surface's number alone gives no access to a process that was never sent the port.
    (O1 8867)
27. The seed rises by one with each lock for writing, not for reading, and is common to all
    processes. (O1 8860-8871)
28. A lock held by one process does not keep another from locking. (O1 8872)
29. A surface lives until its last holder is gone, also when its maker has let go. (O1 8873)
30. A surface reads as in use once a Mach port for it was made, and as free after the process
    that had received the port and raised its use count has exited. Which of the two held it
    is open. (O1 8863-8864, 8869-8871, 8874-8875)
31. For a surface made directly with IOSurface, the default row length is a multiple of 128
    bytes; the memory comes in whole 16 KiB pages. (O1 8876-8889)
32. A row length that is asked for is kept as it is, even 257. The limits are 16384 pixels a
    side and 32768 bytes a row. (O1 8890-8898)
33. IOSurface does not check a pixel format; CoreVideo does. (O1 8899-8929)
34. An implicit CATransaction commits in a run-loop observer of order 2,000,000, before the
    loop waits and when it exits. (O1 8939-8940)
35. An explicit transaction commits at its end when nothing was waiting before it, and
    otherwise with the implicit one. `flush` commits at once, except inside an explicit
    transaction. (O1 8941-8944)
36. On a thread without a run loop the commit happens as the thread ends. (O1 8947)
37. A replaced surface became free 23 ms after the commit that replaced it. A surface shown by
    a window that is ordered out stays in use. Once. (O1 8950-8953)

### Input

38. An event goes to the application, the window and the view, within a millisecond. But
    `mouseMoved:` and `mouseEntered:` of a tracking area come before the application's
    `sendEvent:`. (O3 42-44, 216-219; O4 240-242, 329-332)
39. A mouse event has a time, window number, place in the window, click count, button,
    pressure, movement, event number and modifiers. (O3 217, 646)
40. Quick clicks in one place count 1, 2, 3, 4. (O3 425, 469, 503, 533)
41. The button's release has the count of its press for every press of up to 167 ms (left) and
    227 ms (right), all of them in place, and 0 for all nine presses of 284 ms or longer, each
    of which moved the pointer or dragged a window. (O3 217-3229; O4 173-400)
42. Pointer moves arrive every 8.1 ms (median) on a 60 Hz display. (O3, `type=moved` and
    tracking-area lines)
43. An event reaches the program 0.7 ms (mouse) and 2.3 ms (keys) after its time, in the
    median. (O3, O4 `age-ms`)
44. A program that did not read events for 12 s then got its two clicks with their original
    times and counts, entered and exited events up to 4.9 s old, and a single pointer move,
    first and with a new time. No key was pressed meanwhile. Once. (O4 343-402)
45. Shift, then b, gives flags-changed, key-down, key-up, flags-changed. When Shift goes up
    first the key-up says `b`. (O4 71-100)
46. A trackpad's scroll has phases began (1) and changed (4), and a two-finger touch that does
    not scroll gives may-begin (32) and cancelled (16). (O4 42-57; O3 653-656)
47. A held key gives further key-downs marked as repeats, the first after 500 ms and then every
    84 ms with this owner's settings. (O4 103-138)
48. Activation: will become active, window becomes main, window becomes key, did become
    active. Deactivation: will resign, resigns key, resigns main, did resign. (O1 9079-9083;
    O4 301-312)
49. Between two windows of one program: old resigns key, new becomes key, old resigns main, new
    becomes main. (O1 9086-9089)
50. `makeKeyAndOrderFront:` does not make a window key while its program is not active.
    (O1 9075, 9084)
51. A press that first has to make its window key asks the view `acceptsFirstMouse:`, and is
    not delivered when the answer is no. Seen with an event the probe made. (O1 9103-9109)
52. Dragging a title bar gives one will-move, then a did-move about every 100 to 120 ms. Once.
    (O4 173-221)

### Displays

53. A display mode is a size in points, a size in pixels and a rate. In every mode the
    pixels are one or two times the points. The current mode draws 3420x2224 pixels, more
    than the largest mode of one pixel a point, 2560x1664. (O1 8959-8973)
54. `CGDisplayPixelsWide` gives points. (O1 8957)
55. A display link ticks at the display's rate; its target time is one of its own
    steps after its frame time: one refresh at 60 a second, two at 30.
    (O1 8977-8980, 8984-8986)
56. A display link asked for 30 or 24 a second at 60 Hz gives 30. (O1 8982-8993)
57. A view's display link does not tick while its window is ordered out or off every display.
    (O1 8994-8995)

### Failure

58. A window goes when its process ends, by any exit or signal: 4.2 ms after SIGKILL in the
    median, 9.9 ms at worst in 20 tries. (O1 9002-9008)
59. It also goes when its process calls `exec`. (O1 9009)
60. The windows of a stopped or busy process stay as they are, on screen. (O1 9010-9017)
61. A change made before the process stopped turning its run loop is not seen until the loop
    turns. (O1 9018-9019)

### What AppKit and CoreAnimation add

62. A window that is ordered out or closed resigns main first and then key, the reverse of
    claims 48 and 49. (O1 9099-9100, 9123-9125; O4 445-446)
63. Live resizing posts will-start, several did-resize and did-end; the release that ends it
    does not pass through `sendEvent:`. Once. (O4 244-262)
64. Around each real press the application also gets `pressure` events and a system-defined
    event of subtype 7. (O3 212-222)
65. The context given to `drawRect:` is not a bitmap: its size, row length and depth read 0.
    (O1 8930-8936)
66. A titled window is kept below the menu bar. Its minimum and maximum size do not limit a
    size the program sets. (O1 8795-8798)
67. A CVDisplayLink calls back about 24 ms before its output time. (O1 8999)
68. Two layer changes in one turn give one layout and one draw. A layer reads back its new
    value at once; the completion block of a 0.25 s animation ran after 251 ms. (O1
    8945-8948)
69. Within a turn the program's own list of its windows can differ in order from what the
    server then has. (O1 8722, 8726, 8729-8730)

## State and formats

Measured times, in milliseconds, median and worst of 100, at 60 Hz on battery. They are
goals for the design's budgets and never expected values of a test.

| Action | Median | Worst | Source |
|---|---|---|---|
| Show a window, until the server has it | 16.2 | 31.0 | O1 9027 |
| Move a window, until the server has it | 6.9 | 17.3 | O1 9040 |
| Resize and draw again, until the server has it | 8.1 | 38.9 | O1 9043 |
| Commit until the frame is on the display | 25.4 | 33.8 | O1 9044 |

A blank 400x300 window costs its program 32 KiB; the same window in one colour, 544 KiB.
(O1 9050, 9053)

## Tests

| Claims | Test on the host | Test on GRAPHYX |
|---|---|---|
| 7, 8, 15, 37, 61 | `skylight_client` | `windowserver/windows`, `windowserver/failure` |
| 7-10, 12, 13, 15-18, 37 | `skylight_scene`, `skylight_server` | `windowserver/windows` |
| 16 | `skylight_shadow` | none: it takes a picture |
| 25-36 | none: they need the kernel or CoreAnimation | `windowserver/drawing` |
| 39-41, 44, 45, 47, 48, 50 | `skylight_router`, `skylight_hid` | `windowserver/events` |
| 24, 49, 51, 52, 62-69 | none: they are AppKit's or CoreAnimation's | the probe each cites |
| 55-57 | `skylight_pacer`, `skylight_server` | `windowserver/displays` |
| 58-60 | `skylight_server` | `windowserver/failure` |

The suites are in `Tests/host/`.

The probes themselves become the tests on GRAPHYX: the same program, and the lines of O1 to
O4 as what to compare with, without times, numbers of processes and this Mac's display.
None of these tests exists yet; the design's work packages make them.

## Open points

Asked, and not answered by the runs so far:

- Every claim on 26.5 and natively on x86_64 (R14 to R21).
- What starts the server, and what a program sees when the server dies. It may not be
  stopped on a Mac in use. Our restart is therefore our own design and claims nothing about
  macOS.
- Whether claim 41's zero comes from the movement or from the time held: every press that
  moved was also held for 284 ms or longer. A press held still for two seconds would tell
  (`windowserver/events`, a new step).
- Whether a frozen program's title bar can be dragged, and whether the server or the program
  moves the window (claim 52).
- A real click on an inactive program's window (claim 51), momentum after a flick, and clicks
  on transparent parts of a window.
- Keys pressed while a program is frozen (claim 44).
- Which program becomes active when the active one ends or hides.
- 120 Hz, variable rates, several displays, mixed scales, displays coming and going.
- What is on the glass for shadows, opacity and very high levels.
- Whether deeper pixel formats change the stored pixels.
- After the key window was ordered out, the program's other window did not become key
  (O1 9099-9101): the rule is unknown.

Not asked by any probe yet. Each needs a probe and a request before its part is written:

- the pointer's picture: who sets it, when it changes back, hiding;
- menus, sheets, pop-overs and modal sessions; tabs;
- drag and drop, and the pasteboard;
- Spaces, Mission Control, Stage Manager, and full screen between displays;
- input methods, dead keys and keyboard layouts;
- gestures other than scrolling; tablets; Force Touch beyond pressure;
- accessibility, screen capture, and window sharing with permission;
- secure event input;
- the lock screen, fast user switching and sleep.
