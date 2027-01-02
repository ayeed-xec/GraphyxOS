<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The window server: work packages

Who builds what of [WINDOWSERVER.md](WINDOWSERVER.md), in what order, and how each part is
accepted. Written so that an agent with this repository and nothing else can take one package.

## How to use this

1. Give one agent one package: paste "Brief for every package", then the package's own section.
2. Packages of one step can run at the same time. No two of them write the same file.
3. A package is done when its command exits 0 on the coordinator's machine, not when its agent
   says so. Then someone who did not write it reviews it against the header, line by line.
4. The coordinator alone changes headers, this file and every file outside a package's list.

| Step | Packages | Can start when |
|---|---|---|
| 1 | WS-1 region tests, WS-2 wire, WS-3 scene, WS-4 compositor tests, WS-5 router, WS-6 pacer, WS-7 shadow, WS-8 HID | now |
| 2 | WS-9 client, WS-10 server | WS-9: WS-2 done. WS-10: all of step 1 done |
| 3 | WS-11 both ends joined, restart, benchmark | step 2 done |
| 4 | WS-20 to WS-27, the machine | see each; most wait for other subsystems |
| any | WS-30 probes for the open points | now; needs a Mac and its owner |

State on 2026-12-30: headers are settled (read by three agents who had not written them).
Step 1 is done: WS-1 to WS-8 are built and each host suite passes, on branch
`wp/windowserver-step1`. Step 2 can start.

## Brief for every package

> You work in the GRAPHYX repository, a macOS-compatible operating system. You build one
> package of its window server.
>
> **Read first, in this order:** `AGENTS.md`; `Docs/CONTRIBUTING.md`; `Docs/design/WINDOWSERVER.md`;
> the headers your package names, under `PrivateFrameworks/SkyLight/src`; the claims of
> `Docs/spec/windowserver.md` your package names; `Tests/host/io82574l/` as the model of a
> host test.
>
> **The headers are the contract.** Implement every function and every rule in their comments. Do
> not change them. When one is wrong, contradicts another or leaves a case open, take the
> safest reading, test it, and report it under "Contract questions".
>
> **Write only the files your package lists.** Do not commit, stage, stash or switch branches.
> Others work in the same tree.
>
> **Where the code may come from.** Your own work from the headers, the spec and public standards.
> Never from Apple's binaries, leaked code, or GPL programs, and no text copied from Apple's
> headers. A value from a public Apple header may be used as a number.
>
> **Code.** C11 (`-std=gnu11`), 4 spaces, at most 100 columns, the style of `ws_region.c`. First
> two lines:
> `// SPDX-License-Identifier: BSD-2-Clause` and `// Copyright (c) 2026 The GRAPHYX Authors`
> (`#` in scripts and TOML). Only C11 headers. No global state, no clock, no input or output
> in the library code. Comments say why, not what. Every allocation may fail, and then the
> function reports it and leaves things as they were.
>
> **Tests** go in `Tests/host/skylight_<name>/`: `check.c`, `run.sh`, `test.toml`, and `fuzz.c` where
> the package says so. `run.sh`:
> - builds into `${BUILD_DIR:-$(mktemp -d)}`, and deletes nothing;
> - uses `-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
>   -Wstrict-prototypes -Wmissing-prototypes` with
>   `-fsanitize=address,undefined -fno-sanitize-recover=all`, with clang, and again with gcc-14
>   when it is installed; when not, it prints exactly
>   `skylight_<name>: PARTIAL SKIP gcc-14: not installed`, and the word "skip" nowhere else
>   (`io82574l`, the model otherwise, words this differently: do not copy that line);
> - runs the fuzzer with libFuzzer when the toolchain has it, else its own loop with a fixed seed,
>   for a few seconds;
> - ends with the line `skylight_<name>: <n> checks, 0 failed`, and that exact line is `expect` in
>   `test.toml`. So the number of checks may not depend on time, machine or compiler.
>
> Expected values come from the header, the spec or a second simple implementation in the test,
> never from what your code printed.
>
> **Run it** in a new folder each time:
> `BUILD_DIR="$PWD/.scratch/skylight_<name>/run1" bash Tests/host/skylight_<name>/run.sh`
>
> **Report:** the files you wrote; the command, its real exit status and last line; contract
> questions and how you read each; anything not verified, under "Not verified:". Do not say
> that something passes unless you ran it.

## Step 1

### WS-1 Region tests
- **Files:** `Tests/host/skylight_region/{check.c,run.sh,test.toml}`. The code is
  `server/ws_region.c`: report a bug in it with a failing case, do not edit it.
- **Test:** add, subtract, intersect, copy, contains, area, bounds and simplify against a bitmap
  on a small grid, over many random sequences from a fixed seed. After each step no two
  rectangles overlap and none is empty. Also: `WS_COORD_MAX` and `WS_SIZE_MAX`; empty
  rectangles; use again after
  `ws_region_free`; growth past the first capacity; a failed allocation (replace `realloc` when
  compiling the file into the test) leaves the region as it was. Results need not pass
  `ws_rect_valid`.

### WS-2 Wire format
- **Files:** `shared/ws_wire.c`; `Tests/host/skylight_wire/{check.c,fuzz.c,run.sh,test.toml}`.
- **Header:** `ws_wire.h`.
- **Build:** encode, decode, commit writer and reader. At the top of `ws_wire.c`, a table of every
  message and every change: offset, size, field. It must be enough to write a decoder from.
- **Rules:** bytes are read and written one by one, with no structure casts. Floating values are
  copied bit by bit, and not-a-number or infinity is refused in both directions. The header
  gives the checks, their order and their status codes. The encoder refuses what the decoder
  would. Not checked here: ownership,
  `ws_rect_valid`, window flags, surface sizes. Those are the scene's and the server's.
- **Test:** every type and kind there and back with all fields different; bytes written by hand
  from the table for a HELLO and a commit of two changes; every message cut at every length;
  each unused byte set; the limits, and one past them. **Fuzz:** any bytes; what decodes is
  encoded again and must be the same bytes.

### WS-3 Scene
- **Files:** `server/ws_scene.c`; `Tests/host/skylight_scene/{check.c,fuzz.c,run.sh,test.toml}`.
- **Headers:** `ws_scene.h`, `ws_region.h`. **Claims:** 7, 9, 12, 13, 15 to 18, 37, 58.
- **Build notes:** check a whole commit and get all memory for it before changing anything, or
  work on a copy. Surface damage is in pixels of the surface: map it to points outward. Damage
  of 64 rectangles or fewer comes from `ws_region_simplify`; cover is never simplified. A window
  that is ordered out loses its place, and needs an ORDER to come back.
- **Test:** the steps of `ordering()` in `Tests/probes/windowserver/windows/main.m`, without the
  child windows, against the orders in O1 lines 8715 to 8727 (O1 to O4 are the results files the
  spec names); any 32-bit level; opacity 1.5 and -1; sizes 0x0 and 20000x20000; place 100000;
  covered and uncovered as in claim 18; a client gone; restore after another epoch, of a present
  number and of one in use; two clients with the same surface number; one surface on two
  windows; one replaced twice in a commit; a failing change at each index, after which nothing
  can be seen to differ. **Fuzz:** random commits of several clients against a simple model on a
  small grid: order, owner, and damage and cover cell by cell. Damage may be too large, never
  too small; cover must be exact. Also: displays added, moved and taken away;
  the 4096 limit; numbers not used again; NaN, unknown flags and kinds; damage outside the
  surface; ORDER beside another client's window, and beside one that is gone; at most 64 damage
  rectangles; shadow damage, and none of it for a change inside the contents; the order of
  releases, and one withdrawn; each allocation failing in turn.

### WS-4 Compositor tests
- **Files:** `Tests/host/skylight_composite/{check.c,bench.c,run.sh,test.toml}`, and corrections
  in
  `server/ws_composite.c`, which was written by an agent that was cut off. A throwaway test
  found no wrong pixel, but nothing in the tree proves it.
- **Header:** `ws_composite.h`.
- **Test:** against a slow drawing pixel by pixel, written from the formulas in the header, on
  many random scenes from a fixed seed: places off the display, scales 1 to 4, stretched
  pictures, opacity 0, 1 and between, odd row lengths, several damage rectangles, colours larger
  than their alpha. Pixels outside the damage, row padding and the layers' pictures are
  unchanged. Every
  `WS_ERR_INVALID` leaves the target unchanged. `stats` shows that a hidden layer costs nothing. A
  failed allocation leaves the target unchanged. More than 1024 uncovered pieces give the same
  pixels; damage larger than `ws_rect_valid` allows is taken.
- **Benchmark** (`-O2`, no sanitizers, prints before the last line, never fails the test):
  1710x1112 points at scale 2: one opaque window over all; 30 windows, half of them see-through,
  all damaged; the same with 100x20 points damaged; 4096 crossing one-point lines. Median and
  worst of 100, beside the design's budgets.

### WS-5 Input router
- **Files:** `server/ws_router.c`; `Tests/host/skylight_router/{check.c,fuzz.c,run.sh,test.toml}`.
- **Header:** `ws_router.h`. **Claims:** 39 to 41, 44, 45, 48, 50.
- **Build notes:** queues grow as needed up to the limit; putting and taking one event does not
  depend on the length, except when a full queue has to make room. A window's place in an event
  is the pointer minus the bounds given in that call; for a captured window that is no longer in
  the list, minus its last known bounds. Keep the place for a release with its press, as the
  header says.
- **Test:** counts 1 to 4; too slow, too far, another button, another window; 0 after a drag; 12
  s of input unread, then read; capture outside the window; a second button during a drag; a
  press on nothing dragged over a window; the order deactivated, activated, press; keys to the
  active client's key window, and to none; scrolling over an inactive window; a window and a
  client gone during a capture and with events waiting; `ignores_mouse`; a full queue; the scene
  changing under a still pointer. Also: defaults for 0 and NULL; unknown types and numbers that
  are not finite; no joining across buttons or modifiers; a joined move's number and deltas; the
  count of dropped events; scrolling during a capture; activating nobody, and the active client
  again; each allocation failing in turn. **Fuzz:** every mouse release has its press; entered
  and exited alternate for each window; numbers rise; nothing for a window that is gone but
  releases and exits; memory is bounded.

### WS-6 Frame pacer
- **Files:** `server/ws_pacer.c`; `Tests/host/skylight_pacer/{check.c,run.sh,test.toml}`.
- **Header:** `ws_pacer.h`. **Claims:** 55, 56.
- **Test:** with a budget above 0 and no report between, begin at the wake time, or up to
  `budget_ns` - 1 later, gives exactly the promised refresh; 1 ns before the wake time it gives
  0. Over many random schedules with reports that jitter by less than a quarter of a refresh,
  it gives one less than half a refresh from the promise, except when a report less than half a
  refresh before the promise came before the wake time: that was the promised refresh, and
  begin gives the report plus `refresh_ns`. No refresh is composed twice. Two changes make one
  frame; a change during composing waits for the next; no report for a long time; a `now`
  before the first refresh and near `UINT64_MAX`; a zero refresh time, and a budget not below
  it; an old report; begin with nothing waiting. Never compute `v - budget` or `now + budget`
  before comparing. Divisors: (60,60) 1, (60,30) 2, (60,24) 2, (60,0) 1, (60,120) 1, (120,24)
  5, (120,50) 2, (0,5) 1.

### WS-7 Shadow
- **Files:** `server/ws_shadow.c`; `Tests/host/skylight_shadow/{check.c,run.sh,test.toml}`.
- **Headers:** `ws_shadow.h`, `ws_composite.h`. **Claim:** 16.
- **Build notes:** the look is ours. Compute the pictures; include no image. An edge is one pixel
  long and stretched, so the corners must not fade towards the edge they meet. An alpha of
  `90 * (1 - d/24)^2` for a pixel at the distance d in points from the window passed all of this
  in a trial; a better look is welcome if it passes too.
- **Test:** for all scales: the eight tiles and the window's bounds together fill the bounds
  grown by the margin exactly once; the alpha never rises from window to margin, is above 0 at
  the window and 0 at the outer pixel; the four sides are mirror images; colours are black and
  never above their alpha; neighbours along an edge and its corner differ by at most 8 of 255; a
  window of 47 points has none; opacity is passed on; bounds at the ends of `ws_rect_valid` make
  no layer the compositor would refuse (return 0 instead); scales 0 and 5; a failed allocation.
  Compose one with `ws_composite` and look at the pixels.

### WS-8 HID reports
- **Files:** `server/ws_hid.c`; `Tests/host/skylight_hid/{check.c,fuzz.c,run.sh,test.toml}`.
- **Header:** `ws_hid.h`. **Claims:** 45, 47.
- **Sources:** USB "Device Class Definition for HID 1.11" appendix B, "HID Usage Tables" page 7,
  and the key code numbers of the public HIToolbox `Events.h`. Map the keys of a US layout, the
  keypad, F1 to F20, arrows and editing keys. Keypad keys set `WS_MOD_KEYPAD`; arrows and
  function keys set `WS_MOD_FUNCTION`; arrows set both. Home, End, Page Up, Page Down and
  Forward Delete set `WS_MOD_FUNCTION` too, which is a guess until a probe has pressed them.
- **Test:** shift, b, b up, shift up gives flags-changed, down, up, flags-changed; shift, b,
  shift up, b up gives flags-changed, down, flags-changed, up, the last without shift (claim
  45); six keys replaced by six others while all modifiers change, 20 inputs; a move, two
  buttons and the wheel in one report; a display taken away under the pointer; the first repeat
  after 500 ms, then every 84; another key takes over the repeat, its release ends it; late
  calls make one repeat; caps lock stays; too many keys; short reports; left and right modifier
  keys give one bit but two key codes; the pointer against each edge of one display and across
  two that touch. **Fuzz:** any reports: never more than `WS_HID_INPUTS_MAX` inputs, every key
  down gets its up when an empty report follows, the pointer is always in a display.

## Step 2

### WS-9 Client half
- **Files:** `client/ws_client.c`;
  `Tests/host/skylight_client/{check.c,fuzz.c,stand.c,run.sh,test.toml}`.
- **Headers:** `ws_client.h`, `ws_wire.h`. **Claims:** 7, 8, 15, 37, 61. **Needs:** WS-2.
- **Test** with a small server written in the test, which decodes with `ws_wire`: many changes
  become one commit, and which of them replace each other; ORDERs all stay; what the program
  reads back at once; answers out of order; a surface is not free until released; connection
  lost in each state, also with requests waiting; after a restart the server has everything, in
  the right order; a window and a surface that are not given back; changes made while offline; a
  restore of more than
  `WS_WIRE_MAX_OPS` changes and of more than 256 windows; key window, cursor and activity after
  it; the ups, EXITED, releases and PRESENTED that a lost connection makes; a release that
  crosses with a new use; a commit refused; a removal while a change waits; no version in
  common; a list cut in the middle; memory that does not grow when nobody takes answers.
  **Fuzz:** any bytes from the server.

### WS-10 Server
- **Files:** `server/ws_server.c`, `server/ws_screen.c`;
  `Tests/host/skylight_server/{check.c,fuzz.c,bench.c,machine.c,testing.c,run.sh,test.toml}`.
- **Header:** `ws_server.h` and all it joins. **Needs:** WS-1 to WS-8. **Claims:** 8 to 18, 37,
  48 to 50, 57 to 61.
- **Build notes:** the design's sections "Commits and frame timing", "Messages", "Failure" and
  "Security" are the rules here. A surface is unmapped when it was removed and no window or
  cursor shows it any more. The scene does not know cursors: a surface that is both contents and
  cursor is released when both have let it go. The pointer's place is rounded down to whole
  points. A window without contents has no shadow. The compositor takes an opacity of 0.999 for
  1 and the scene does not; that is harmless.
- **Test** with callbacks in memory and messages written by `ws_wire`: each message type, right
  and wrong; nothing before HELLO; one answer to each request, and before its effects; a frame's
  pixels after a commit; buffers of age 0, 1, 2 and 5; no free buffer; two displays, and a
  window on both; a display taken away; PRESENTED once and at the right refresh; a client that
  never reads, for a simulated hour, costs bounded memory and keeps its windows; one that asks
  and never reads is cut off; one cut off comes back under the same epoch, also before its old
  connection is known dead; an event refused by `send` is not lost; drawing that fails is made
  good later; the active client goes or steps back; one that dies at each step; a cursor that
  moves leaves no trail. **Fuzz:** any bytes from several clients with input and refreshes
  between them.

## Step 3

### WS-11 Both ends
- **Files:** `Tests/host/skylight_joined/{check.c,fuzz.c,bench.c,programs.c,run.sh,test.toml}`.
- **Needs:** WS-9, WS-10. **Claims:** all with a host test in the spec's table.
- **Test:** `ws_client` and `ws_server` joined by queues that can be delayed, filled and cut.
  Two programs with several windows: the picture is compared with one drawn by a simple
  reference. **Kill the server** at every message of a script, start one with the next epoch,
  connect the clients again in a fixed order, and require: the same numbers; the same order
  within each program, for a script without ORDERs beside another program's window; the picture
  a reference draws from each program's state in the order they came back; and in it every
  change made with `ws_client_change`.
- **Benchmark:** a commit of 100 changes with 500 windows; press to event; the design's budgets.
  The coordinator then replaces the guessed budgets.

## Step 4: the machine

These are not ready to hand out. Each first needs a short design of its own, and what is in the
second column.

| Package | Waits for | Done when |
|---|---|---|
| WS-20 Mach transport, both ends: messages, surface ports, death notices, audit token, `ws_*_host`. The host maps no more bytes for one program than a limit of its own; takes one message of each client in turn, with input and due frames between them; hands on input in `during_frame` | WS-11. Can be written and tested on a Mac between two processes of ours, under a service name of ours | the joined test passes across two processes |
| WS-21 IOSurface: kernel part, framework, use counts | a design; claims 25 to 33 | `windowserver/drawing` gives the same lines |
| WS-22 Framebuffer display: `boot_args.Video` to user space, `begin_frame`, `end_frame`, 60 Hz beat | a kernel framebuffer service | a test picture in QEMU, compared by checksum |
| WS-23 HID input: USB keyboard and mouse to `ws_hid` | the USB host controller and IOHIDFamily | keys typed into QEMU arrive |
| WS-24 `Services/WindowServer`: `main`, launchd job, epoch file, user | launchd, WS-20 to WS-22 | killed under load, it comes back and the picture with it |
| WS-25 SkyLight's exported functions, CoreGraphics' re-exports | WS-20; upward links in forge; messages for display modes. A function that needs an answer waits for READY and asks again after WS_ERR_OFFLINE | `windowserver/windows` gives the same lines |
| WS-26 NSApplication, NSWindow, NSEvent on SkyLight | Foundation, WS-25. A key event with window 0 goes to the program's own key window | `windowserver/events` gives the same lines, but for `pressure`, `system-defined` and `appkit-defined` ones, which the protocol does not carry |
| WS-27 CATransaction and layers on commits | Foundation, WS-21, WS-25 | the `transaction` lines of `windowserver/drawing` |

### WS-30 Probes for the open points
Each item in the spec's "Open points" becomes a step in an existing probe or a new one, with an
entry in `Tests/probes/REQUESTS.md`. The rules: public APIs and our own windows only; no
picture; no window titles, program or user names, host name, serial number or home path; no
setting changed; nothing that needs a permission. Never stop WindowServer on a Mac in use. Do
first: a press held still for two seconds (claim 41), the pointer's picture, and menus and
sheets, because WS-10 and WS-26 meet them first.

## Contract changes

The coordinator writes here each change to a header after 2026-12-30: date, header, what, and
which packages must look again.

| Date | Header | Change | Look again |
|---|---|---|---|
| 2026-12-30 | `shared/ws_wire.h` | version 2; `WS_WIRE_TOKEN_SIZE` 32; HELLO and WELCOME carry a connection token (ADR-401) | WS-9, WS-10, WS-11 |
| 2026-12-30 | `server/ws_server.h` | `ws_server_config.token`; disconnect keeps numbers free, HELLO claims are checked (ADR-401, ADR-402, ADR-404); created-window budget per program | WS-10, WS-11, WS-24 |
| 2026-12-30 | `client/ws_client.h` | the client keeps its last WELCOME token and presents it in every HELLO after the first | WS-9, WS-11 |
| 2026-12-31 | `shared/ws_wire.h` | version 3; CREATE_WINDOW is answered by WINDOW_CREATED with a ticket, RESTORE_WINDOW carries it (ADR-590); SURFACE_RELEASED has only the surface, its place in the order says the rest | WS-9, WS-10, WS-11, WS-20 |
| 2026-12-31 | `server/ws_server.h` | the callback `token` becomes `seal`; `end_frame` names its refresh and `ws_server_vsync` says which is shown (ADR-592); limits on connections (ADR-591); the server calls `send` by itself | WS-11, WS-20 to WS-24 |
| 2026-12-31 | `client/ws_client.h` | what is remembered and restored (ADR-594); `ws_client_receive` may ask for a message again; LIST and DISPLAY answers are given whole; which refusals wait, and what their value is | WS-11, WS-20, WS-26 |
| 2026-12-31 | `server/ws_router.h` | new: `ws_router_waiting`; `ws_router_window_gone` becomes `ws_router_windows_gone`, for all windows of a commit | WS-5, WS-10 |
| 2026-12-31 | `server/ws_cover.h` | new: what is seen of rectangles over each other, row by row (ADR-596) | WS-3, WS-4 |
| 2026-12-31 | `server/ws_composite.h` | `ws_composite` takes a `pause` to call while it draws; `ws_layer_draws`; opaque pixels are stored once in every case | WS-4, WS-7, WS-10 |
| 2026-12-31 | `server/ws_scene.h` | `visible` is found by the new `ws_scene_update_visibility`, once a frame, and is exact | WS-3, WS-10 |
| 2026-12-31 | `server/ws_server.h` | the callback `during_frame`; VISIBILITY comes with a frame; opacity 0 and shadows in the share (ADR-595); what the host must limit: mapped bytes, messages in turn | WS-20, WS-22, WS-24 |
| 2026-12-31 | `server/ws_composite.h`, `server/ws_cover.h` | `ws_layer_cost`, what a layer takes (ADR-595); `pause` also while the drawing is planned; `ws_cover.steps` | WS-4, WS-7, WS-10 |
| 2026-12-31 | `server/ws_scene.h` | `ws_scene_update_visibility` returns a status and changes nothing without memory; windows off screen are reported in no set order | WS-3, WS-10 |
| 2026-12-31 | `server/ws_server.h` | the share counts what drawing takes, not points; `during_frame` may come before `begin_frame`, and everything but input is refused in it | WS-20, WS-22, WS-24 |
| 2026-12-31 | `server/ws_screen.h`, `shared/ws_table.h` | new, used by `ws_server` and `ws_client` alone | WS-9, WS-10 |
| 2026-12-31 | `server/ws_server.h` | `ws_server_connect` takes `struct ws_program_id`: pid, its version, user (ADR-652); the version is in what `seal` gets; 3072 connections for one user | WS-10, WS-11, WS-24 |
| 2026-12-31 | `transport/ws_port_server.h` | `ws_port_server_remove_source`, for a display that goes; 32 sources instead of 16, for the ports of the displays and of input devices (ADR-657) | WS-24 |
| 2026-12-31 | `server/ws_server.h`, `transport/ws_port_displays.h` | `ws_server_numbers_left`, for a server that ends in time; `ws_port_displays_swapped`, for what the program says of itself (ADR-658) | WS-24 |
| 2027-01-02 | `server/ws_server.h`, `server/ws_scene.h`, `server/ws_book.h` | `ws_server_config.book`, memory that outlives the server, NULL for none; `ws_scene_keep_order`; the first ORDER ABOVE 0 of a restored window gives it its place back (ADR-666); `seal` gets a third kind of input | WS-3, WS-10, WS-24 |
| 2027-01-01 | `server/ws_server.h` | the callback `replaced`; limits on windows and surfaces for a user and for all, surfaces counted for the program, and on what lists wait (ADR-659) | WS-10, WS-11, WS-20 |
| 2027-01-01 | `transport/ws_port_server.h`, `transport/ws_port_message.h` | `ws_port_server_config.admits`, who may connect; ACCEPT may say WS_ERR_NOT_OWNER (ADR-661) | WS-20, WS-24 |
| 2027-01-01 | `transport/ws_port_client.h`, `transport/ws_port_memory.h` | new: `ws_port_client_take`, for a run loop; the wake time is now for a new client, and near while something waits for room; the server's half of the memory is in the new `transport/ws_port_mapping.h`. SkyLight.framework has the client half: `<SkyLight/SkyLight.h>` (ADR-662) | WS-25, WS-26 |
| 2027-01-01 | `server/ws_hid.h` | several devices: `ws_keyboard_device`, `ws_mouse_device`, which the reports take too; new, one key, button or move at a time: `ws_keyboard_key`, `ws_keyboard_release`, `ws_mouse_move`, `ws_mouse_buttons`; no limit of six keys (ADR-663) | WS-8, WS-23 |
| 2027-01-01 | `server/ws_hid_events.h` | new: the queue and the events of the kernel's event services, read with every check | WS-23 |
| 2027-01-01 | `server/ws_hid_merge.h` | new: one order of inputs from all devices, by time; an input is given again when the server had no memory; after a loss the kernel is asked what the keys do | WS-23 |
| 2027-01-01 | `transport/ws_port_input.h`, `ws_port_io.h` | new: the devices of IOHIDFamily for `ws_hid_merge`; the calls to IOKit that it shares with `ws_port_device.c` | WS-23 |
| 2027-01-01 | `server/ws_hid.h` | new: `ws_mouse_place`, for tablets | WS-23 |
| 2027-01-01 | `transport/ws_port_displays.h` | new: `ws_port_displays_bounds`, for the pointer | WS-23 |
| 2027-01-01 | `server/ws_scene.h` | nothing in the interface: `ws_scene_apply` changes the scene in place and takes back what it did, so a commit costs what it changes | WS-3, WS-10 |
