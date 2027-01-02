<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The window server

How GRAPHYX puts windows on the screen and brings input to programs (S22, wave 4). This is
the design; what macOS does is in [the spec](../spec/windowserver.md) (cited here as "claim
n"), why we chose this is ADR-400, and who builds what, with a brief for each package, is in
[WINDOWSERVER-WORK.md](WINDOWSERVER-WORK.md). It replaces the window server sections of
`archive/07-graphics.md`.

The headers under `PrivateFrameworks/SkyLight/src` are part of this design. Where this text
and a header disagree about a function, the header is right and this text has a bug.

## What exists today

| Part | State |
|---|---|
| All headers named here | written; they compile |
| `ws_region.c` | written; suite `skylight_region` |
| `ws_composite.c` | written; 60,000 random scenes match a slow reference; suite `skylight_composite` |
| `ws_scene.c`, `ws_router.c`, `ws_pacer.c`, `ws_shadow.c`, `ws_hid.c`, `ws_wire.c` | written; a suite each under `Tests/host/skylight_*` |
| `ws_client.c`, `ws_server.c`, `ws_screen.c` | written; suites `skylight_client`, `skylight_server`, and `skylight_joined` for both |
| the transport | written, and runs in GRAPHYX; [WINDOWSERVER-TRANSPORT.md](WINDOWSERVER-TRANSPORT.md), suite `skylight_transport`, boot test `smoke-windowserver.sh` |
| the display | written, and runs in GRAPHYX; same document, suites `skylight_swap` and `skylight_displays`, boot test `smoke-windowserver-display.sh` |
| `Services/WindowServer` | written, and runs in GRAPHYX as launchd's job (ADR-658); suites `windowserver_epoch` and `windowserver_book`, the `service` plan of the same script |

GRAPHYX has launchd (`Services/launchd`), libxpc (`Libraries/libxpc`) and display drivers (ADR-610
to ADR-616). It has IOSurface (ADR-660), and no HID driver and no CoreAnimation yet. So the server
is built from the inside out: everything that is logic is plain C that runs and is tested on any
host, and the parts that need the machine are thin and come last.

## Goals

1. A program's windows appear, move, stack and vanish as claims 7 to 24 say.
2. No program can block the server, crash it, or read another's pixels or input.
3. The server can die and come back without programs losing their windows.
4. The budgets below hold with the software compositor in a virtual machine.

Not in the first version, and left out on purpose: GPU composition, colour management,
Spaces, full-screen animation, minimise animation, menus and sheets as anything but ordinary
windows, drag and drop, pasteboard, input methods, screen capture, accessibility, hardware
cursors, pointer acceleration, variable refresh. The section "Later" says where each will
attach.

## Processes and components

```
 program                                   WindowServer
 AppKit, CoreAnimation
   | exported functions
 SkyLight (client half)                    SkyLight (server half)
   ws_client      commits, restart           ws_server     joins the parts below
   ws_wire        bytes            <------>  ws_wire       bytes
   transport      Mach messages              transport     Mach messages, death notices
                                             ws_scene      windows, order, damage
                                             ws_cover      what of them is seen
   pixels in IOSurface  - - - port - - ->    ws_composite  layers into a display buffer
                                             ws_shadow     shadow pictures
                                             ws_router     input to clients, queues
                                             ws_hid        HID reports to input
                                             ws_pacer      when to compose
                                             display       the framebuffer
```

- The client half is SkyLight.framework. The server half has its source beside it and is built into
  `Services/WindowServer`, so that no program loads it (ADR-662). macOS has both in the framework,
  and its server is a `main` that calls it (claims 1 to 3).
- The server runs as its own user without privileges. launchd starts it, keeps it alive, and
  holds its Mach service, which clients cannot find before it is ready. macOS hides seven of
  its services so, but not the main one (claim 5), and its job file has no `KeepAlive`
  (claim 2); both are our choices.
- The Dock and window-tiling policy are programs, not parts of the server.
- `ws_screen` is what the server keeps for one display: its pacer, the damage it owes, and what
  the last frames drew. `ws_table.h` has the table by number and the list that both halves use.
- Dependencies go one way: `ws_types` <- `ws_wire`, `ws_region`, `ws_router`, `ws_pacer`;
  `ws_region` <- `ws_cover` <- `ws_scene`, `ws_composite`; `ws_composite` <- `ws_shadow`;
  `ws_router` <- `ws_hid`; `ws_pacer`, `ws_region`, `ws_shadow` <- `ws_screen`; all of them <-
  `ws_server`. The client half
  uses only `ws_types`, `ws_wire` and `ws_table`.
  No file under `shared/`, `server/` or `client/` includes a system header beyond C11's.

## Threads

The server's logic runs on one thread. There is one writer and so no lock, and every order of
events can be replayed in a test. The transport and the display have threads of their own only
where the kernel makes them wait, and they hand work to the one thread. If composing ever
takes more than the budget, it moves to a second thread with a copy of the layer list; the
layer list is already a value for that reason. Until then the host may hand on input while a frame
is drawn (`during_frame`), and nothing else.

One message costs up to about 15 ms, refused or not, and most far less: 1.3 ms for a refused commit
of 1024 changes, 3 to 4 ms for one that orders or shows other surfaces, 14 ms for one that destroys
1024 windows. What other programs have adds next to nothing.
Nothing in the server limits how many a client sends. So the host takes one message of each client
in turn, and looks for input and for a frame that is due between any two of them.

## The scene

`ws_scene.h`. A window has an owner, bounds in whole points, a level, an opacity, flags, and
at most one surface. "On screen" (ordered in) and "visible" (some of it is uncovered on a
display) are two states (claims 17, 18).

- **Order.** One list, front to back, holds the remembered places of the windows that are
  ordered in. What is shown is that list sorted by level with a stable merge sort, held as
  window indices, and a table maps each window number to its index, so a commit on n windows
  costs n log n and never n squared. A level change does not touch the list, which gives
  claim 9 with no special case.
- **Levels** are not limited (claim 12). The pointer is not a window and is drawn over all.
- **Groups.** The server knows no child windows. AppKit moves a group with several changes in
  one commit, and all of a commit is seen at once (claim 10).
- **Commits.** All changes of one commit happen, or none does. The caller learns which was
  at fault.
- **Damage** is collected as rectangles. More than 64 are replaced by their bounds as soon as
  they are collected, because drawing a little too much is cheaper than a long list and no
  commit may grow it without limit. Only a window that is on screen at that op makes damage: a
  change or a destroy of an off-screen window is silent, and ordering one in dirties what it
  shows then.
- **Cover.** A window is covered only by windows that say they are opaque, have opacity 1 and
  have contents. `ws_cover` finds it row by row, exactly, however the windows lie, and once for
  a frame, because it depends on everybody's windows and a commit must not (ADR-596).

## Surfaces

`ws_surface_info` in `ws_wire.h`, `ws_client_add_surface`, `map_surface` in `ws_server.h`.

- The first version has one format: 32-bit BGRA, colour multiplied by alpha, as in
  `ws_composite.h`.
- The client chooses a number and sends it with a port. The port gives the access; the number
  is only a name between this client and the server (claims 25, 26).
- The host half checks that the memory really has `height * row_bytes` bytes, because making a
  surface checks little (claims 32, 33). A program can change or shrink nothing afterwards
  that would make the server read outside the mapping.
- **Who may write when.** A lock does not keep others out (claim 28). So a program draws into
  one surface while the server shows another, and gets the first back with SURFACE_RELEASED.
  Two surfaces a window are enough; a third avoids waiting. A program that draws into a shown
  surface tears its own window and harms nobody else. Answers and releases come in one
  order, so a release that comes before the answer to a new use of the surface is of the old one.
- A window with nothing drawn has no surface and costs no pixels.

## Commits and frame timing

1. AppKit and CoreAnimation change windows through SkyLight. `ws_client_change` gathers.
2. The run-loop observer of claim 34 calls `ws_client_commit`: one message.
3. The server applies it at once and marks displays dirty. The program gets its REPLY.
4. `ws_pacer` says when to compose: `budget_ns` before the next refresh. All commits that came
   before that moment are in the frame.
5. `ws_server_compose` draws only damage. A buffer that is `age` frames old also needs the
   damage of the frames it missed; the server keeps the damage of the last 3 frames, and an
   older or unknown buffer is drawn whole.
6. At the refresh the program gets PRESENTED with the time, once for each commit, by the clock
   of the main display. A commit that changed no pixel gets it at the next refresh too, so
   that a program can always use it to pace itself. So the host reports refreshes as long as
   `ws_server_wants_vsync` says, not only when a frame was drawn.

macOS shows a commit at the second refresh after it (17 to 34 ms, the spec's times table). With
composing late in the interval, ours can be shown at the first. A display link is made in the
client from PRESENTED times and `ws_pacer_divisor`, and stops while a window is not visible
(claims 56, 57).

## The compositor and shadows

`ws_composite.h`, `ws_shadow.h`. Layers go in front to back, and a pixel under an opaque layer
is never touched, so cost follows the visible damaged pixels. `ws_server` makes the layer list
for each display: the pointer's picture, then for each window front to back its surface and
then its shadow's eight tiles. The software compositor stays as the reference when a GPU
backend comes: both must give the same picture. It cuts
the picture into pieces, each with the layer that is seen there. When that makes more than 1024
uncovered pieces, more than 2048 planned for one damage rectangle, or a million comparisons, it
draws by the row sweep of `ws_cover` instead, which has a bound: rows times layers, and no opaque
pixel stored twice (ADR-596). While it draws it calls back every few ms, so that input can be taken
in between.

Known cost: a window with round corners cannot say it is opaque, so its whole area is blended
and it covers nothing. The answer, if the benchmark shows it matters, is a flag with an opaque
rectangle inside the window. It is not in the first version. For the same reason the first
version shows the bare background between a round corner and the shadow, which begins at the
window's square bounds.

## Input

`ws_hid.h`, `ws_router.h`. Device reports become `ws_input`, the router chooses the client, and
events wait in that client's queue until it takes them.

- Input is delivered when it comes, not at the refresh (claim 42), with the device's time.
- Several keyboards act as one, and so do several mice (ADR-663).
- `ws_port_input.h` opens each event service of IOHIDFamily and shares a queue with it. `ws_hid_merge.h`
  gives the oldest event of all queues first, keeps an input that the server had no memory for, and
  asks the kernel for the state of the keys after a queue may have been full (ADR-664). A device that
  is pulled out lets go of what it holds.
- A tablet, and the pointer of a virtual machine, says a place, which is one of the main display
  (ADR-665).
- The user's settings are not read yet: they are in preferences, which this process cannot read before
  it has CFPreferences. The keys are `InitialKeyRepeat` and `KeyRepeat` for the two times of the
  repeat, and `com.apple.mouse.scaling` for the speed, all of the global domain. R500 asks for their
  defaults and units, R501 for the curve of the acceleration.
- The first press captures the pointer for its window until all buttons are up. That window
  comes from the hit test, not from hover, so a hung client whose ENTERED could not be queued
  is still activated and gets the press, its drag and its release.
- Clicks are counted in the server (claim 40). The count of a release after a drag is 0. A
  press held long without moving keeps its count, a choice where the evidence is open.
- Focus is in two steps: the server knows the active client, the client says which of its
  windows is key (claims 48 to 50). A press on another client's window makes that one active.
  `acceptsFirstMouse:` is AppKit's business: the press is always delivered with the
  activation before it (claim 51).
- A client may ask to become active with ACTIVATE. The first version always agrees. Refusing
  one that steals the focus is a policy for later, at that one place. When the active client
  goes or steps back, the client of the front window at level 0 among the others' follows it;
  macOS's rule is not known.
- A program that does not read loses only the pointer's path and old scrolls: moves and
  compatible scrolls (same window, modifiers, phase and momentum phase) are joined, the oldest
  scroll is evicted when the queue is full, and presses, key presses with the place kept for
  their release, and APP_ events are kept up to `queue_limit` (one place stays free for an APP_
  event). macOS was seen to keep presses (claim 44); for keys and scrolls this is our choice.
- The server sends key codes and modifiers. Characters are made in the client, for each event
  from the modifiers of that moment (claim 45). The router remembers the modifiers of the last
  input, so EXITED, ENTERED and APP_ events made without an input carry them too.
- **Open: a key release goes to the app active at that moment**, not necessarily the one that
  got the press: the kept place for a KEY_UP moves to the active client when the active client
  changed while the key was held. Whether macOS does the same is not known; a probe is needed
  (hold a key, switch apps, release it, and see which app gets the release).
- **Open: there is no secure-input design.** The router has no state for secure keyboard entry
  (password fields) and gives every key to the active client. What macOS does, and the
  interface to ask for it, need a probe first.

## Messages

`ws_wire.h` is the protocol. It is private and may change with any release (ADR-07), because
both ends are ours; HELLO agrees on a version so that a program linked statically by mistake
fails cleanly.

- Every request has one answer, so a client can wait for it. Events and notices have serial 0.
- **Slow readers.** The server never waits for a client. When the transport is full, events stay
  in the router's queue. Of the notices, VISIBILITY keeps only the last for each window,
  SURFACE_RELEASED the last for each surface, and a client has at most 1024 commits without their
  PRESENTED. A notice waits in the thing it is about and needs no memory (ADR-593). Only answers can grow without end: a request is open until its whole answer is taken,
  and a client with more than 1024 open ones is disconnected. A list is one request. So a
  stopped program keeps its windows (claim 60), and a hostile one cannot fill the server's
  memory.
- **Order for one client:** the REPLY of a commit, then what the commit caused. When a full
  transport has room again: answers and notices in their order, then events.
- **A commit that is refused** leaves the client's belief wrong, so the client half sends what all
  its commits so far should have made (ADR-594). A correct client meets this only when memory or a
  limit runs out.
- **A window's number comes with a ticket** in WINDOW_CREATED, and RESTORE_WINDOW gives both back
  after a restart (ADR-590).
- **A commit's bytes** are private to the server and unchanged until all its ops are read; the
  reader reads to the end and checks that the ops read equal the commit's count before it
  applies any of them (`ws_wire.h`, `ws_server.h`).

## Failure

| What happens | What the server or client does |
|---|---|
| A program dies or calls `exec` | its port dies; `ws_server_disconnect` removes its windows, surfaces, queue, capture and focus (claims 58, 59) |
| It stops or hangs | nothing (claim 60) |
| It sends nonsense | it is disconnected; nothing of the message is applied. It may connect again as a new connection, with new numbers, and it may ask for its old windows by their tickets; nobody else gets those numbers (ADR-402, ADR-590) |
| It asks for too much | WS_ERR_LIMIT: 4096 windows, 12288 surfaces, 1024 changes a commit, 1,048,576 windows made by one program in an epoch, over all its connections (ADR-403); 8 connections for a program and 4096 in all, given back when they end (ADR-591) |
| Memory runs out in the server | the request fails with WS_ERR_NO_MEMORY, whole; the scene stays as it was |
| No free display buffer, or drawing fails | the damage stays owed and the frame waits for the next refresh (ADR-592) |
| The server dies | see below |

**Restart.** launchd starts a new server with another epoch. The epoch is in the top bits of
window numbers, so a new number is never one a program still holds. Each client sees its
connection die, connects again, and asks for each window with the ticket it got for it
(ADR-590): a window comes back to the process it was made for, and to no other. Its surfaces are
added again (their memory lives on, claim 29); `ws_client_connected` has the steps, and
`ws_client_lost` what the program is told meanwhile, so that no drag, held key or wait for a
frame hangs. The restore takes as many commits as it needs, so a program with very many
windows may show them in steps. The order of the windows on screen is in a file that the server
maps beside the epoch's (ADR-666): each window goes back to its place among those of other programs,
whoever comes back first, and until then its place waits. Levels hold over places. Of the windows of
one program the program says the order. The program that was active is so again when it is back.
Without the file the windows of who comes back last are in front. Neither file outlives
the boot, and neither do the programs. Input under way is lost. `/var/run` keeps the last epoch (ADR-658); after 127 it starts again
at 1 with a new key, and windows of the round before are then not given back.

## Security

- The owner of a connection is what the kernel's audit token says, never what a message says.
- Every index, count, size and enumeration from a client is checked once, in `ws_wire_decode`,
  `ws_server_receive` or `ws_scene_apply`, and the headers say which.
- A client can change only its own windows. It can name another client's window only to place
  its own beside it.
- LIST_WINDOWS and QUERY_WINDOW give place, level and owner of any window, as macOS does. They
  give no title and no pixels: the protocol has no way to ask for them yet.
- A number that CREATE_WINDOW gave out is never given to another window in the same epoch
  (ADR-402). A client gets an old number
  back only with that window's ticket, which the server can check for its process without having
  kept anything (ADR-590): one that lies gets nothing of another program's.
- The token of a WELCOME (ADR-401) does one thing: it ends the same process's former connection
  when that is still here.
- A program can create WS_SERVER_CREATED_WINDOWS_MAX windows in an epoch, counted across its
  connections; reconnecting does not refill the budget (ADR-403).
- In one frame a program's see-through layers take at most 16 times what one window of the
  display's size takes, the memory they read included (ADR-595), so one that piles up glass cannot
  stop the picture for the others. Opaque windows cost at most the display, however many there are
  and however they lie (ADR-596).
- Only root and the console's user may connect (ADR-661). One user's programs together have limits
  too, for connections, windows, surfaces and lists, which are below those for all (ADR-659).
- The server limits how many surfaces a program has, not their bytes: 12288 of up to 2 GB each. The
  host counts the bytes it maps for each program, over all its connections, and refuses
  the surface that goes past its limit (WS-20).
- A keystroke goes to the active client alone. There are no event taps.
- `ws_wire.c`, `ws_scene.c` (with `ws_cover.c`), `ws_router.c`, `ws_hid.c`, `ws_server.c` and
  `ws_client.c` each have a fuzzer, and so have two programs joined to the server.

## SkyLight's exported functions

SkyLight exports the names programs import (claim 6). Start with the public functions that
CoreGraphics re-exports, in this order: window list, displays and modes, events, cursor. A
private `SLS` or `CGS` name is added only when a real program is seen to need it (a census
under `Docs/spec/census`) and what it does is known from public documentation or a probe. A
name alone is no specification.

## Displays

The first display is the boot framebuffer, which the loader already describes to the kernel
(`Boot/loader/video.c`, `boot_args.Video`). It has one buffer and no refresh signal, so the
display half draws into its own memory, copies what `end_frame` calls drawn, and makes a 60 Hz
beat from a timer. A virtio-gpu driver is next, then real hardware. Scale is a whole number
1 to 4. A mode drawn with more pixels than the panel has, as the current one on the Mac studied
seems to be (claim 53), needs a scaling step after composition and is for later. Changing modes
needs messages the protocol does not have yet.

## Budgets

Measured with `Tests/host` benchmarks now, and on GRAPHYX when it runs there. The goals come
from the times seen on macOS and from P6 and P7 of `archive/11-quality.md`.

| What | Goal |
|---|---|
| Input arrives until the client has it | 1 ms median |
| Commit until PRESENTED at 60 Hz | 25 ms median, 34 ms worst |
| Dropped frames in 60 s of a steady load | under 0.5 % |
| Window gone after its program dies | 10 ms |
| Composing 100x20 points of damage | 0.2 ms |
| Composing a full 1710x1112 display at scale 2, 30 windows | 8 ms |
| Applying a commit of 100 changes with 500 windows | 1 ms |

The last three are measured by the `skylight_composite` host suite on Apple M4, macOS 26.6.2,
Apple clang 21.0.0, `-O2`, a 1710x1112 display at scale 2, median and worst of 100 runs:
one opaque window over the display 0.9 / 2.2 ms; 30 windows half see-through, all damaged
3.9 / 4.5 ms; 100x20 points damaged 0.001 / 0.009 ms; 4096 crossing one-point lines
36.3 / 40.8 ms. The profile of the 30-window scene was 66 % `blend_row` and 34 % `copy_row`;
`blend_row` now does four pixels at once in 16-bit lanes and `copy_row` sets the alpha byte
in one pass.

Through both halves, on 2026-12-31, with `Tests/host/skylight_joined/bench.c` on a slower machine
(Linux, Intel Xeon 2.80 GHz virtual machine, clang 21.1.8, `-O2`):

| What | Goal | Median | Worst |
|---|---|---|---|
| Input until the program has it, 500 windows | 1 ms | 0.002 ms | 0.04 ms |
| Commit until PRESENTED at 60 Hz, simulated refreshes | 25, 34 ms | 12.5 ms | 20.6 ms |
| 500 windows gone after their program dies, the frame included | 10 ms | 1.7 ms | one run |
| 100x20 points of damage, 30 windows, scale 2 | 0.2 ms | 0.017 ms | 0.61 ms |
| A full 1710x1112 display at scale 2, 30 windows | 8 ms | 13.0 ms | 16.5 ms |
| A commit of 100 changes with 500 windows, both halves | 1 ms | 0.23 ms | 0.30 ms |
| Restart and restore of 500 windows, the frame included | none | 2.7 ms | 3.3 ms |

The full display is over its goal on this machine only: the compositor alone takes 10.9 ms there
for the scene it does in 3.9 ms on the M4. The time between processes is not in these numbers, and
the dropped frames of a steady load wait for GRAPHYX itself. At the limits (4096 windows, 12288
surfaces), `skylight_server`'s benchmark gives: an empty commit 0.005 ms, CREATE_WINDOW 0.003 ms, a
commit of 1024 changes up to 14 ms, a client with 3072 windows and all its surfaces gone 2.2 ms.
A change of the order walks all places (ADR-666): with 1024 windows a commit of one ORDER takes
0.05 ms, and 0.53 ms when 15360 places of windows that never came back fill the book, on the machine
that runs the host tests.

One program that lies its windows as badly as it can, on 1710x1112 at scale 2, on the same machine
with the same benchmark, before the fix and after:

| Case | Before | After |
|---|---|---|
| A frame, 68 opaque lines before 4000 opaque windows of the display's size | 76 s | 13 ms |
| The same before 4000 of nearly its size | 75 s | 17 ms |
| The same, 60 lines before 4000 of one point | 227 ms | 33 ms |
| Another program's commit of one change beside those | 34 ms | 0.43 ms |
| A frame of a program past its share of see-through layers | 318 ms | 313 ms |
| The pointer moved over them, a frame | 312 ms | 0.09 ms |
| A frame, 427 to 1710 narrow see-through windows of one surface of 16384x8192 | 1.5 to 1.7 s | 90 to 104 ms |
| The same surface as 60 see-through windows not stretched | 171 ms | 174 ms |
| The same surface as 855 narrow opaque windows | not measured | 51 ms |
| A frame after 32760 windows of eight programs went off the screen, and one was made | 2.0 s | 16 ms |
| A commit of 1024 other surfaces beside those | 67 ms | 4 ms |
| A commit that orders 1024 windows beside those | 33 ms | 3.4 ms |
| The longest that an input waits, a frame of 32760 windows | 20 to 24 ms | 16 ms |

Later the limit for all became 16384 windows (ADR-659), and the benchmark uses 16000 of four programs.
On a shared machine in the cloud (x86_64, clang 21.1.6), where numbers are larger than above, the
commit of new contents for one window, which was a copy of the whole scene before:

| Case | Before | After |
|---|---|---|
| With no other windows | not measured | 0.00008 ms |
| Beside 15360 windows of 15 other programs | 1.0 ms | 0.00009 ms |

The review's size reproductions, before the fixes (`e6f33890`) and after, on the same Apple
M4, macOS 26.6.2, Apple clang 21.0.0, `-O2` (the review's Linux numbers in brackets):

| Case | Before | After |
|---|---|---|
| Scene, 1024 windows on 3840x2160, set bounds off screen | 61.9 ms, 262,656 damage rects (1.0 s) | 0.11 ms, 0 rects |
| Scene, order those 1024 windows in | 236.4 ms (4.1 s) | 0.35 ms |
| Scene, client gone with 3000 windows | 4.8 ms, 3000 rects (16.2 s) | 0.32 ms, 1 rect |
| Scene, drain visibility of 4096 windows | 8388 ms (11.7 s) | 0.016 ms |
| Scene, one change beside 4096 windows | 5.58 ms median (21 ms) | 0.32 ms median |
| Region, 28 adds inside one 40x40 rectangle | 115 rects, 0.0020 ms | 1 rect, under 0.0001 ms |
| Router, window gone with 3900 queued events | 1.69 ms median | 0.010 ms median |
| Compositor, 330 opaque points before 3766 see-through columns | 278.3 ms median (1.8 to 2.7 s) | 58.3 ms median |

These times are reported by the benchmarks in `Tests/host/skylight_scene/bench.c`,
`Tests/host/skylight_region/bench.c`, `Tests/host/skylight_router/bench.c` and
`Tests/host/skylight_composite/bench.c`; the limits the suites check are counts of work, not
times.

## Later

| Feature | Where it attaches | What is missing first |
|---|---|---|
| GPU composition | a second `ws_composite` | a GPU driver |
| Hardware cursor | the display callbacks | a display driver with one |
| Colour spaces, deep colour | `ws_surface_info`, `ws_layer` | probes with a picture taken |
| Spaces, full screen between Spaces | a set number on each window in the scene | a probe |
| Minimise and full-screen animation | server-side transforms on a layer | a scaling compositor path |
| Menus, sheets, pop-overs | AppKit, with levels and order | a probe of their events |
| Drag and drop | a capture that crosses clients, in the router | a probe; the pasteboard |
| Screen capture | a request with a permission check; `WS_WINDOW_PRIVATE` holds | the permission service |
| Input methods, key layouts | the client half | a probe; the layout files |
| Accessibility, event taps | the router's input side | the permission service |
| Pointer acceleration, gestures | `ws_hid` | a probe (R501); a HID driver |
| Key release after an app switch | the router's key path | a probe: hold a key, switch apps, release |
| Secure input | the router's key path | a probe of macOS, then a design |
