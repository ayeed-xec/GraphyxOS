<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# AppKit 26.5

The parity target is macOS 26.5's `AppKit.framework` on x86_64 and arm64: the same public
classes, selectors, functions, constants and notifications, the same behaviour, and the same
geometry of every standard control and window part, so that an unmodified Mac application
shows its windows and works. After it come the programs a desktop needs: the menu bar, the
Dock and loginwindow.

This document is phase A0: design only. It adds no framework code. Apple publishes no source
for AppKit, so every line is ours, written from public documentation and from what our probes
measure on a Mac (ADR-990). Where nothing was measured, this text says "not measured".

## Sources

| Id | Source |
|---|---|
| D1 | Apple's public documentation of AppKit, developer.apple.com/documentation/appkit |
| D2 | Apple's public documentation archive: Cocoa Event Handling Guide, View Programming Guide, Window Programming Guide, Cocoa Drawing Guide, Text System Overview, Resource Programming Guide, Pasteboard Programming Guide, Menu Programming Topics, Auto Layout Guide |
| D3 | Apple's Human Interface Guidelines, developer.apple.com/design/human-interface-guidelines (words and published numbers only, never its pictures) |
| D4 | Apple's documentation index, counted in `Docs/spec/parity/appkit.md` |
| O1 | `Docs/spec/windowserver.md`, claims measured by `Tests/probes/windowserver/*` on macOS 26.3 |
| O2 | probe `Tests/probes/appkit/classes` (R370), not run yet |
| O3 | probe `Tests/probes/appkit/metrics` (R371), not run yet |
| O4 | probe `Tests/probes/appkit/colors` (R372), not run yet |
| O5 | probe `Tests/probes/appkit/frames` (R373), not run yet |
| C1 | `Docs/spec/census/appkit-demand.md`, what real programs import |

Not a source, ever: Apple's compiled code taken apart, private headers extracted from it, the
old desktop tree, Cocotron-lineage code (ADR-161), GNUstep (LGPL), any GPL or LGPL program.
The Objective-C runtime's public introspection in a probe is allowed, and reports names,
superclasses and images, never method bodies.

## What Apple ships

1. AppKit is one framework with the install name
   `/System/Library/Frameworks/AppKit.framework/Versions/C/AppKit` (D1; the version letter is
   `pending-probe` `appkit/classes:image`).
2. Apple's index lists 694 classes and 347 protocols for AppKit (D4). Which image each class
   is in is `pending-probe` `appkit/classes:class`. Some classes with an AppKit header are
   expected in other images, as Foundation showed for CoreFoundation (ADR-312): the class is
   then built in that image and AppKit re-exports it. Not measured yet.
3. A program reaches AppKit by `NSApplicationMain`, by `+[NSApplication sharedApplication]`,
   or through a nib or storyboard named in its `Info.plist` (D1, D2).
4. Since macOS 10.14 a view of a program linked on a current SDK is drawn into a layer, and
   the window's contents are a tree of layers (D1, "layer-backed"); O1 claim 34 saw the
   implicit transaction commit in a run-loop observer of order 2,000,000.

## Architecture

```
 program
   NSApplication  run loop, event queue, activation, main menu, modal sessions
   NSWindow       one window of the server, its frame view, key and main state
   NSView tree    layers, layout, display, hit test, tracking, cursor rectangles
   controls, cells, text system, menus, panels, documents, nib loading
   -----------------------------------------------------------------------
   theme          our drawing of every standard part, from measured numbers
   drawing        NSGraphicsContext, NSBezierPath, NSColor, NSImage, NSFont
   -----------------------------------------------------------------------
   display link to the server (one file group, `src/server`)
 QuartzCore (layers, transactions)   CoreText (fonts, lines)   CoreGraphics (contexts, paths)
 SkyLight, client half               Foundation, CoreFoundation, objc4, libdispatch, libxpc
```

Rules that hold for every part:

- **One seam to the window server** (ADR-993). Only `src/server` includes SkyLight's headers.
  It owns the connection, turns server events into `NSEvent`, and turns window changes into
  commits. Everything else in AppKit speaks to it in AppKit's terms.
- **The main thread owns the user interface** (ADR-1003). The connection, windows, views and
  the responder chain are touched on the main thread only, as macOS requires of programs (D1).
  What is documented as safe on any thread (`NSColor`, `NSImage` reading, `NSEvent` class
  queries, posting an event to the queue) takes its own lock.
- **ARC** for all AppKit sources (ADR-990). Toll-free paths into CoreFoundation use bridge
  casts; there is no class cluster in AppKit that needs manual retain counts.
- **Logic that needs no object is C** (ADR-1004): key translation, colour conversion, the
  constraint solver, region and rectangle arithmetic, text line breaking tables, the
  pasteboard's type store, nib archive reading. These build and are tested on any host with
  sanitizers; the Objective-C classes on top are tested in GRAPHYX images.
- **Public names are Apple's exactly; inside, plain names.** No prefix of ours. A private
  Apple class name is added only when a real program is seen to need it (C1) and its
  behaviour is known from documentation or a probe.
- **No part is a placeholder.** A class enters a phase when its behaviour can be written
  whole for that phase's scope; a method that is declared is implemented. What waits is
  absent from the headers, not present and empty.

### Application and the event loop

- `NSApplication` is one object per process. `-run` loops: take the next event in the wanted
  run-loop mode, `-sendEvent:`, let windows update, drain the autorelease pool.
- The loop sits on `CFRunLoop`, which exists. `NSRunLoop` is Foundation's step 2 and is used
  where the public API names it (`nextEventMatchingMask:untilDate:inMode:dequeue:`); until
  then AppKit's own code uses `CFRunLoop` directly, as the modes are the same strings.
- The connection's receive port is a version 1 run-loop source (`CFRunLoopSourceContext1`,
  used directly, not through `CFMachPort`): `getPort` gives `ws_port_client_port`, and
  `perform` gives the received message to `ws_port_client_take` and returns no reply. AppKit
  then drains the client's notices into its event queue. `take` consumes the message's
  rights and the buffer stays the run loop's. When `take` has no room, AppKit drains the
  notices and calls `ws_port_client_turn` until it says false.
- A run-loop timer stands at `ws_port_client_wake_time`, is set again after every `take` and
  `turn`, and calls `turn`: it is what connects a program again after the server died.
- Source and timer are in the common modes and in the event tracking and modal panel modes.
- **The event queue** is AppKit's, in the program: events from the server, events the program
  posts (`postEvent:atStart:`), and AppKit's own (application-defined, periodic). Matching by
  mask, peek without dequeue, and `discardEventsMatchingMask:beforeEvent:` work on it.
- **Activation** follows O1 claims 48 to 50: will-become-active, window becomes main, window
  becomes key, did-become-active; the reverse on deactivation. The server knows the active
  program and AppKit tells it the key window. `activateIgnoringOtherApps:` and `activate`
  send ACTIVATE; whether the server agrees is the server's policy.
- **Commit point.** A run-loop observer before waiting and at exit sends the gathered window
  changes as one commit, after the layer transaction's observer (O1 claim 34), so that one
  turn of the loop is one frame.
- **Modal sessions, sheets and tracking loops** are inner loops on the same queue in
  `NSModalPanelRunLoopMode` and `NSEventTrackingRunLoopMode`. Their event order is
  `pending-probe` (R375, not written yet).
- **Termination**: `terminate:` asks the delegate and documents, posts
  `NSApplicationWillTerminateNotification`, and calls `exit`.

### Events

- One `NSEvent` wraps one server event, or one made by the program. Types, modifier flags and
  key codes have the values of the public headers; the server's are already equal to them.
- **Coordinates** (ADR-994). The server counts whole points from the top left of the main
  display, y down. AppKit counts from the bottom left of the primary screen, y up, in
  fractions. `src/server` converts, with the primary screen's height; nothing else knows the
  server's direction.
- **Characters are made in the program** (O1 claim 45; ADR-996): the key code and the
  modifiers of that event go through the current key layout. `characters`,
  `charactersIgnoringModifiers` and `charactersByApplyingModifiers:` come from it. Dead keys
  and input methods belong to the text input phase (A8).
- **Routing** (D2, O1 claims 48 to 51): key events to the key window and its first responder,
  up the responder chain, then the window, its delegate, the application, its delegate; key
  equivalents first to the key window's view tree, then the main menu; pointer events to the
  view under the pointer by hit test; a press on a window that is not key first asks
  `acceptsFirstMouse:`. Scroll events go to the view under the pointer.
- `NSResponder` carries the chain, `nextResponder`, the default methods that pass an event
  on, `doCommandBySelector:`, `tryToPerform:with:` and error presentation.

### Windows and screens

- One `NSWindow` is one server window, made when the window first needs its number
  (`defer:`), with a ticket so that it comes back after a server restart without the program
  noticing (ADR-590, ADR-594).
- A window has a **frame view** of ours that draws the title bar, its buttons and the
  border, and holds the content view. Style masks choose the frame view's parts. Its
  geometry (title bar height, button places, corner radius, resize zones) is measured
  (`pending-probe` `appkit/frames:*`) and its pictures are ours (see "The look").
- **Levels** are the public constants; child windows and groups are moved by AppKit in one
  commit, because the server knows no children (WINDOWSERVER.md, "The scene").
- **Contents.** In phase A1 a window has one plain surface in the server's format (32-bit
  BGRA, premultiplied) filled with its background colour, and two of them alternate as the
  server asks. From phase A3 the contents are the root layer's, rendered by QuartzCore into
  the same surfaces; the window owns the surfaces in both cases, so the change is inside
  `NSWindow`.
- Moving and resizing by the user are tracked by the program that owns the window, as
  `performWindowDragWithEvent:` implies (D1); live resize lays out and draws each step.
- `NSScreen` lists the server's displays: frame, visible frame (without menu bar and Dock,
  told by those programs, see "System programs"), backing scale factor, refresh rate.
  `NSApplicationDidChangeScreenParametersNotification` follows DISPLAYS_CHANGED.

### Views and layers

- `NSView` is a tree with frame, bounds, transforms, flipped coordinates, autoresizing,
  hidden state, and `needsDisplay`. Every view in a window has a layer from QuartzCore
  (ADR-995); `wantsLayer` is honoured but the default is layer-backed, as on macOS for
  programs linked on a current SDK (claim 4).
- **The display cycle** runs once a turn, before the commit: update constraints, layout,
  then display. `drawRect:` draws into the layer's backing store through an
  `NSGraphicsContext`; `wantsUpdateLayer` and `updateLayer` avoid the backing store.
- Hit testing, tracking areas (entered, exited, moved, cursor update), cursor rectangles,
  tool tips, focus rings and drag destinations are `NSView`'s.
- Animation uses QuartzCore: the `animator` proxy, `NSAnimationContext`, implicit layer
  animations. Durations and curves of standard animations are measured, see "The look".

### Drawing

| Class | Over | Notes |
|---|---|---|
| `NSGraphicsContext` | `CGContext` | a stack per thread, `currentContext`, flipped state |
| `NSBezierPath` | `CGPath` | elements, winding, dashes, hit test, flattening |
| `NSAffineTransform` additions | Foundation's class | `concat`, `set`, path transform |
| `NSColor`, `NSColorSpace`, `NSColorList` | `CGColor`, `CGColorSpace` | component colours, catalog colours that follow the appearance, pattern colours |
| `NSGradient`, `NSShadow` | CoreGraphics | |
| `NSImage`, `NSImageRep`, `NSBitmapImageRep`, `NSPDFImageRep`, `NSCustomImageRep` | `CGImage`, ImageIO | representations by size and scale; named images; symbol images are ours |
| `NSFont`, `NSFontDescriptor`, `NSFontManager`, `NSFontCollection` | CoreText | the system font is a font of ours or of an open licence, see "The look" |
| `NSStringDrawing`, `NSAttributedString` additions | the text system | one layout path with `NSTextField` and `NSCell` |

`NSColor` is the one drawing class that phase A1 needs and can hold without CoreGraphics:
components in sRGB, generic, device and grey spaces, conversion between them, HSB, blending,
and the constant colours. Conversions are C and host-tested against the published formulas
(IEC 61966-2-1 for sRGB).

### The text system

TextKit 1 is built first, TextKit 2 second, both over one storage and one CoreText
typesetting core (ADR-997):

- `NSTextStorage` (an `NSMutableAttributedString`), `NSLayoutManager`, `NSTextContainer`,
  `NSTypesetter`, `NSGlyphGenerator` are TextKit 1. String drawing, cells, the field editor
  and every program older than macOS 12 use them, and `NSTextView` must serve a program that
  asks for its `layoutManager` at any time.
- `NSTextLayoutManager`, `NSTextContentStorage`, `NSTextLayoutFragment`,
  `NSTextLineFragment` are TextKit 2, the default of a new `NSTextView` on macOS 12 and later
  (D1). They come in the phase after TextKit 1 works.
- Which of the two real programs use most is not measured; the census request R377 decides
  whether this order stands.
- Text input: `NSTextInputClient`, `NSTextInputContext`, key bindings
  (`interpretKeyEvents:`, `doCommandBySelector:`; the standard bindings' table is
  `pending-probe`), marked text, then input methods as a later phase with the server's
  input-method path (WINDOWSERVER.md, "Later").
- Undo through `NSUndoManager`; find, spelling and substitutions are later phases with the
  services behind them.

### Controls and cells

- `NSControl` with target and action, `sendAction:to:from:` through the responder chain,
  control sizes, and `NSCell` where the public API still has cells: `NSButtonCell`,
  `NSTextFieldCell`, `NSSliderCell`, `NSPopUpButtonCell`, `NSSegmentedCell`, table cells.
  Programs subclass cells and override their drawing, so a control draws through its cell.
- The standard look of a control is not in the control: it asks the theme (below) for
  metrics and drawing by part, state, size and appearance. A control's
  `intrinsicContentSize`, `alignmentRectInsets`, baselines and cell rectangles are the
  measured numbers (`pending-probe` `appkit/metrics:*`).
- Order of controls: by the census's rank, not the alphabet (see "Phases").

### Menus

- The menu's data is in the program: `NSMenu`, `NSMenuItem`, key equivalents, validation
  (`validateMenuItem:`, `NSUserInterfaceValidations`), the Services, Window and Help menus
  filled by `NSApplication`.
- **Pulled-down menus, pop-up menus and context menus are windows of the program** at the
  public pop-up menu level, drawn and tracked by AppKit in `NSEventTrackingRunLoopMode`. So
  custom item views, delegates that fill a menu when it opens, and validation work without
  crossing a process.
- **The bar is drawn by the menu bar program** (ADR-998). The active program
  publishes the titles of its main menu's top items and is told when one is pressed, with
  the place under it; the program then opens that menu as its own window. See "System
  programs" for the protocol. Who owns the bar's windows on macOS is not measured; R374 (not
  written yet) asks what a program sees of it among its own windows.
- Key equivalents are resolved in the program, before the bar is involved.

### Nibs and storyboards

- A compiled nib is a keyed archive of the objects Interface Builder made, with the
  connections as objects (D2, Resource Programming Guide). `NSNib` and
  `-[NSBundle loadNibNamed:owner:topLevelObjects:]` unarchive it with `NSKeyedUnarchiver`
  (Foundation's step 6), make the connections, and send `awakeFromNib`.
- Each archived class needs `initWithCoder:` with the keys Interface Builder writes. Those
  keys are learned by a probe that compiles xib files of ours with the Mac's own tool and
  prints the archive's keys and classes (R376, not written yet). Nothing is read out of
  Apple's binaries. Current tools also write a second, compact container; its layout is
  learned the same way, from files made from our own input, and documented in this spec
  before a reader is written. Not measured yet.
- Storyboards compile to nibs plus a property list; `NSStoryboard`, scenes, segues and
  `NSViewController`/`NSWindowController` load on top of `NSNib`.

### Pasteboard, drag and drop, services

- `NSPasteboard` is a client of a pasteboard server, a daemon of its own (ADR-999) that
  holds, for each named pasteboard, a change count, the owner, and items by type. Data is
  lazy: the owner promises types and is asked for data when somebody reads.
- The client's logic is a C core: type names and their old and new forms (`NSPasteboardType`
  and the `NS…Pboard` names), items, change counts, promise bookkeeping. It speaks to a
  store through one interface. Phase A1 has the in-process store, which is what a pasteboard
  with a unique name private to one program is; the general, find, font, ruler and drag
  pasteboards become the server's when the daemon lands (A11), with no change to the class.
- `NSPasteboardWriting`, `NSPasteboardReading`, `NSPasteboardItem`, and the standard
  conversions (string, URL, file URL, colour, image, RTF) are AppKit's.
- Drag and drop needs a pointer capture that crosses programs in the server's router and the
  drag pasteboard (WINDOWSERVER.md, "Later"); `NSDraggingSession`, `NSDraggingItem`,
  `NSDraggingDestination` are written when both exist.
- Services (`NSServicesMenu`, `NSRegisterServicesProvider`) need the pasteboard server and a
  services registry; a later phase.

### Documents, panels

- `NSDocument`, `NSDocumentController`, `NSWindowController`, `NSViewController`: the
  document architecture over Foundation's files, URLs and undo.
- Alerts, sheets, `NSPanel`, `NSColorPanel`, `NSFontPanel`: AppKit's own windows.
- `NSOpenPanel` and `NSSavePanel`: on macOS a sandboxed program's panel is shown by a
  service outside the program, which is how the program gets access to the chosen file (D1).
  Ours follows that: a panel service owns the browser window and hands back a URL with the
  access; an unsandboxed program may use the same service. Its protocol is designed in its
  phase (A10), after the sandbox's file extensions exist.
- Printing (`NSPrintOperation`, `NSPrintInfo`, the print panel) needs a PDF context from
  CoreGraphics and a print system; a late phase.

### Accessibility

`NSAccessibility` protocols and the older informal protocol are answered by every standard
view and cell from the start of each class (role, label, value, frame, children), because
adding them afterwards means touching every class twice. The path out of the process (the
accessibility server and its permission) is a later phase with the window server's
(WINDOWSERVER.md, "Later").

### Appearance and the theme

- `NSAppearance` with the public names: aqua, dark aqua, the high-contrast forms, and the
  vibrant ones. `effectiveAppearance` is inherited down the view tree from the application's,
  which follows the user's setting and the accent and highlight colours (`NSUserDefaults`,
  Foundation's step 7; until then the default is aqua with the blue accent).
- **The theme** is one internal part that draws every standard piece: window frames,
  buttons in each bezel style, text field bezels, sliders, steppers, scrollers, progress
  bars, segmented controls, pop-up arrows, menu backgrounds and highlights, focus rings,
  table headers and selections. It takes: part, state (enabled, pressed, on, key window,
  first responder), control size, appearance, scale. It gives: metrics and drawing. Controls
  never draw a standard look themselves, so the look is in one place, is measured in one
  place, and is tested by rendering parts to bitmaps on the host.
- Materials (`NSVisualEffectView`, macOS 26's glass) need blur and blending behind a window
  in the compositor; a later phase with QuartzCore and the server.

## The look

The owner's wish is that GRAPHYX looks exactly like macOS. The rule (ADR-992):

**Measured and matched, as numbers.** An application laid out for macOS must look right, so
these are equal to macOS 26 wherever a probe measured them:

- sizes, insets, margins and spacing of every standard control at every control size;
- alignment rectangles and baselines; intrinsic and fitting sizes for given titles;
- title bar and toolbar heights, window button places and sizes, resize zones, corner radii,
  shadow extents, minimum window sizes, cascade steps;
- menu item heights, indents, separator heights, key-equivalent column rules, menu bar
  thickness;
- system colours as component numbers for each appearance, accent and contrast setting;
- font sizes, weights and line metrics the system chooses for each text style and control
  size;
- behaviour: which part of a control reacts, key equivalents, focus order, tracking rules,
  repeat delays and intervals;
- animation durations and timing curves of standard transitions.

A number comes from a probe's results file, printed by public API on a real Mac (`frame`,
`intrinsicContentSize`, `alignmentRectInsets`, cell rectangle methods, colour components,
font metrics) or worked out from a bitmap the probe drew itself and reduced to numbers in
memory. What no probe measured is "not measured" here and is not claimed to match.

**Original, always.** Everything that is a picture or a design is ours:

- glyph shapes of the system font (a typeface of ours or under an open licence that
  `Docs/DESIGN.md` 5 accepts; the probe takes line metrics and widths as numbers so that
  text takes the room it takes on macOS, and never outlines);
- symbol images: our own set, drawn by us, with our own shapes. `+[NSImage
  imageWithSystemSymbolName:…]` answers for the names programs ask for with our drawings;
- named system images, window button pictures, check marks, arrows, disclosure triangles;
- cursors, icons of programs, files and folders, wallpapers, sounds;
- the drawing code of every control, and the way gradients, shadows and materials are made.

**Never:** copying Apple's images, icons, symbols, fonts, cursors, sounds or wallpapers;
tracing them pixel for pixel; committing a picture taken of Apple's artwork. A probe commits
numbers and hashes only. It may render a control off screen to find an edge, a radius or a
colour, and prints those numbers; the bitmap never leaves the process.

A point that is legally unclear is not decided here: work on it stops and the coordinating
session is asked. Open now: see "Open points", the first two.

## System programs

Each is a program of its own and a later phase. None is part of AppKit or of the server.

### Menu bar

- A program that owns one window a display at the main-menu level: the strip. On macOS the
  status items and the clock are shown by system programs (D3); ours is one program for the
  strip, the application's titles, and the status area.
- **Protocol with applications** (ADR-998), on a Mach service of the menu bar program, found
  through launchd, carried by libxpc, which exists:
  1. `hello`: the program's process is known from the audit token, never from the message.
  2. `titles`: the ordered top-level titles of the main menu, each with an id, enabled state
     and whether it is the application menu; sent when the main menu changes. Text only.
  3. `open(id, rect)` from the bar to the active program when a title is pressed or the
     pointer moves to another title while a menu is open; the program opens that menu as its
     own window under `rect` and tracks it.
  4. `closed(id)` from the program when tracking ends, so that the bar takes its highlight
     off.
  5. `status-item` messages for `NSStatusBar`: a program gives a length and a layer or
     surface for its item; the bar gives its place and forwards presses.
  The bar shows the titles of the program the window server says is active. A program that
  hangs keeps its titles on the bar and does not stop the bar.
  What a program sends is not trusted: the number of titles, the length of each and the
  rate of messages are bounded, the bar never waits for a program, and a program that breaks
  the protocol loses its connection.
- It tells the window server the height it takes, which becomes part of every program's
  `-[NSScreen visibleFrame]`. That message does not exist in the server's protocol yet (see
  "Needs from others").

### Dock

- A program with one window a display at the Dock's level, which shows running and kept
  programs, starts them (through launchd or a launch service, designed in its phase), and
  shows minimised windows.
- From the server it needs what the design left open: the right to activate another
  program (the first version of ACTIVATE always agrees; the policy of who may activate
  belongs in the router and must name the Dock), a list of programs with windows, a picture
  of a minimised window, and the space it takes for `visibleFrame`.
- From AppKit: `NSDockTile`, `NSApplication`'s dock menu and badge, `NSRunningApplication`
  and `NSWorkspace`'s launch calls, which speak to the Dock and the launch service.

### loginwindow

- The first program of a graphical session. It is started by launchd, shows the login
  window, checks the password (Security and the directory service, which do not exist yet),
  then starts the user's session: the user's launchd domain, the menu bar, the Dock.
- From the server and the system it needs three things that are open today:
  **secure input** (while a password field has the focus no other program may get keys; the
  router has no such state, and macOS's rule needs a probe first); **who owns the console**
  (`/dev/console` is given to the user at login and taken back at logout, by loginwindow as
  root); and **a level above everything** for the login and lock screens with a rule that
  only loginwindow may use it.
- It is the last of the three, because it needs the most that does not exist.

## Phases

One pull request a phase, on `wp/appkit`, each with its headers, code, host suites, boot
test, spec section and probes. A phase starts when the one before is merged and what it
needs is on `main`. "F n" is Foundation's step n of its accepted order (1 KVO; 2 locks,
threads, run loop, timers; 3 dates, locales, character sets; 4 URLs, files, bundles,
property lists; 5 operations, hash and map tables; 6 archiving; 7 user defaults; 8
attributed strings, formatters; 9 predicates; 11 XPC, distributed notifications).

| Phase | Contains | Needs |
|---|---|---|
| A0 | this design, ADR-990 to ADR-1004, probes R370 to R373, census | nothing |
| A1 application core | headers for the phase; `NSResponder`; `NSEvent`; `NSApplication` loop, queue, activation, termination; `NSWindow` and `NSScreen` with a plain surface; `NSColor` (components); `NSPasteboard` client with the in-process store; key layout core; geometry helpers; `NSRunningApplication.currentApplication`; boot test: a window that reacts to keys | objc4; Foundation F1 and `NSNotificationCenter` (PR 61); `CFRunLoop`; SkyLight's client half and transport as a library for the GRAPHYX targets; a window server in the test image; key input in the server |
| A2 drawing | `NSGraphicsContext`, `NSBezierPath`, `NSColor` complete with colour spaces, `NSGradient`, `NSShadow`, `NSImage` and bitmap reps, `NSFont`, `NSFontDescriptor`, `NSFontManager`, string drawing (single style) | CoreGraphics: contexts, paths, bitmap contexts, colour spaces, images; CoreText: fonts, lines; ImageIO for PNG and JPEG; F 4 (files), F 8 (attributed strings) |
| A3 views and window frames | `NSView` tree, layers, display cycle, hit test, tracking areas, `NSCursor`, frame view with title bar and buttons, move, resize, zoom, minimise, key and main look, `NSWindowController`, `NSViewController` | QuartzCore: layers, transactions, rendering into a surface; F 1 (KVO), F 2 (run loop, timers) |
| A4 theme and first controls | `NSAppearance`, the theme, `NSControl`, `NSCell`, `NSButton`, `NSTextField` as label, `NSImageView`, `NSBox`, `NSProgressIndicator`, `NSSlider`, `NSStepper`, `NSSegmentedControl`, `NSLevelIndicator` | A2, A3; results of R371, R372 |
| A5 menus | `NSMenu`, `NSMenuItem`, key equivalents, validation, context and pop-up menus, `NSPopUpButton`, `NSComboBox` list, main menu and the bar's client | A4; R374; libxpc |
| S1 menu bar program | the strip, titles, status items, clock | A5; launchd session jobs; the server's reserved-space message |
| A6 nibs and bundles | `NSNib`, `NSBundle` additions, `NSApplicationMain`, `initWithCoder:` of all classes so far, storyboards, `NSUserInterfaceItemIdentification`, state restoration's coding | F 4, F 6; R376 |
| A7 layout | Auto Layout (`NSLayoutConstraint`, anchors, guides, priorities; solver in C), `NSStackView`, `NSGridView`, `NSScrollView`, `NSClipView`, `NSScroller`, `NSSplitView`, `NSTabView` | A4 |
| A8 text | TextKit 1, `NSTextView`, field editor and editing in `NSTextField`, `NSSecureTextField`, `NSSearchField`, text input and key bindings, undo, rulers; then TextKit 2 | CoreText typesetting; F 8; secure input in the server |
| A9 data views and bindings | `NSTableView`, `NSOutlineView`, `NSCollectionView`, `NSBrowser`, `NSArrayController` and the controller classes, Cocoa bindings | A7, A8; F 1, F 9 |
| A10 panels and documents | `NSAlert`, sheets, modal sessions, `NSOpenPanel`, `NSSavePanel` and their service, `NSDocument`, `NSColorPanel`, `NSFontPanel`, `NSWorkspace` | A9; F 4, F 7, F 11; a launch service |
| A11 pasteboard server, drag and drop, services | the daemon, the shared pasteboards, dragging, the Services menu | the router's capture across programs; F 11 |
| A12 window features | `NSToolbar`, title bar accessories, window tabs, full screen, `NSPopover`, `NSVisualEffectView`, materials | the server's Spaces and blur |
| S2 Dock | the Dock, `NSDockTile`, `NSRunningApplication` of others | A10; the server's activation policy and program list |
| A13 accessibility out of process, input methods, spelling, printing | each its own pull request | the services behind each |
| S3 loginwindow | login, session start, lock screen | Security, a directory service, secure input, console ownership |

Inside a phase, classes are taken in the census's order (C1). The Swift overlay of AppKit
and what SwiftUI needs of AppKit are not in these phases; they are planned when the Swift
runtime's phase asks (`Docs/SWIFTUI-FEASIBILITY.md`).

### What "done" means for a class

1. Its header is written from the documentation (ADR-310's rule) and declares only what is
   implemented.
2. Every public method does what D1 says, and what a probe measured where one asked.
3. A host suite covers its C core; a program in a GRAPHYX test image covers the class, with
   expected values from the documentation or a results file, never from our own output.
4. Standard parts it draws are compared with the measured numbers by rendering on the host.
5. `forge parity --framework appkit` counts it, and the spec's table says which claims are
   measured.

## Needs from others

| From | What | For | State |
|---|---|---|---|
| window server | `SkyLight.framework` for both targets at `/System/Library/PrivateFrameworks/SkyLight.framework` (version A): the client half, the shared parts and the transport's client, message and memory parts, exporting `ws_client_*`, `ws_port_client_*` and the needed `ws_port_memory_*`; headers as `SkyLight-headers`. The `ws_` names are the private interface between our own frameworks. The client transport already runs on both targets, linked statically into test programs | A1 | agreed; one pull request of the window server session after its PR 70 and PR 71 |
| window server | `bool ws_port_client_take(struct ws_port_client *, mach_msg_header_t *)`: takes a message that the run loop received | A1 | agreed; same pull request |
| window server | key input in a boot test: CONTROL_KEY on the test's control port (key code, down, modifiers, repeat), for a server that the test image starts. The real path (WS-23, HID events into the service) is later and A1 does not wait for it | A1's boot test | agreed; same pull request |
| window server | `Services/WindowServer` and its launchd job. The service admits only root and the owner of `/dev/console` (ADR-661), so a test image that uses it as an ordinary user gives that user `/dev/console` first, as `Tests/images/windowserver-service/main.c` does | A1 onwards | PR 70 |
| window server | window pictures: `ws_port_memory_create` for A1; IOSurface through `ws_port_memory_create_with_right` | A1, A3 | there; PR 71 |
| window server | space reserved by the bar and the Dock; activation policy; program list; secure input; a top level for login | S1, S2, S3 | open in WINDOWSERVER.md |
| Foundation | `NSNotificationCenter` (PR 61) | A1 | in review |
| Foundation | steps 1 and 2 (KVO; run loop, timers, threads) | A3 | not started |
| Foundation | step 4 (bundles, files, URLs, property lists) | A2 images from files, A6 | not started |
| Foundation | step 6 (archiving) | A6 | not started |
| Foundation | step 7 (user defaults) | appearance settings, A4 | not started |
| Foundation | step 8 (attributed strings) | A2 string drawing, A8 | not started |
| Foundation | step 11 (XPC, distributed notifications) | A10, A11 | not started |
| CoreGraphics | geometry types and `CGColor`, `CGColorSpace` | A2 | started (`wp/coregraphics`) |
| CoreGraphics | bitmap contexts, paths, images, PDF contexts | A2, A13 | started |
| CoreText | fonts, descriptors, lines, framesetters, typesetters | A2, A8 | started (`wp/coretext`) |
| QuartzCore | layers, transactions, animations, rendering a layer tree into a surface | A3 | started (`wp/quartzcore`) |

An order change that would help most: Foundation's step 8 (`NSAttributedString` alone,
without the formatters) before its steps 5 and 7, because A2's string drawing and every
control's title need it, and nothing in A2 to A5 needs operations or hash tables. AppKit can
write A1 now, and the C cores of A2, A4 and A7 (colour conversion, the theme's metrics
tables, the constraint solver) before their phases open.

## Tests

- **Host suites**, `Tests/host/appkit_<name>/`: each C core with sanitizers and a fuzzer
  where it reads outside data (key layouts, nib archives, pasteboard data, image data).
- **Image tests**, `Tests/images/appkit/`: Objective-C programs run in GRAPHYX by
  `Tests/boot/smoke-appkit.sh`; they print `appkit: <n> checks, 0 failed`, and the display
  variant compares the screen as `smoke-windowserver-display.sh` does.
- **Conformance**, `Tests/conformance/AppKit/`: the same test source built on a Mac and on
  GRAPHYX, with the Mac's output recorded as the expected lines.
- **Probes**, `Tests/probes/appkit/`: record what macOS does, as numbers.
- **Benchmarks** for each phase, with goals set from a Mac's numbers: time from launch to
  first window; a key press to the changed frame; laying out and drawing a window of 500
  controls; scrolling a table of 100,000 rows. Not measured yet on either system.

## Open points

1. **Key layout tables: answered.** No layout is taken from a probe of Apple's. The source is
   Unicode CLDR's keyboard data, which describes the macOS layouts under the Unicode licence:
   the release is pinned in `VENDORS` and our tables are generated from it when AppKit is
   built. A probe may only compare (equal or not, and how many keys differ). A layout that
   CLDR lacks waits. CLDR `release-43` has the US layout, `keyboards/osx/en-t-k0-osx.xml`;
   the others are not checked yet.
2. **System font widths: decided by the owner, 2027-01-01.** Our system font has the advance
   widths of the Mac's, measured there with public calls; shapes, kerning, font files and
   font names stay out. CoreText owns that work (ADR-936). AppKit takes text widths from
   CoreText and keeps no width table of its own.
3. The image of each class and the framework's version letter (R370).
4. Every control's geometry (R371), colours (R372), window frame geometry (R373).
5. Menus: who owns the bar, item metrics, tracking event order (R374, not written).
6. Modal sessions, sheets and tracking loops: event and notification order (R375, not
   written).
7. Nib archive keys and the compact container (R376, not written).
8. A census of the AppKit classes that real programs import, by name (R377):
   the files in `Docs/spec/census` have only counts for AppKit.
9. Key release after an application switch, secure input, the pointer's pictures: open in
   `Docs/spec/windowserver.md`, needed by A1, A8 and A3.
10. Standard animation durations and curves: no probe designed yet.
