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
| O2 | probe `Tests/probes/appkit/classes` (R370), macOS 26.3 (25D125), Mac15,6, arm64 and x86_64 under translation, `Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt` |
| O3 | probe `Tests/probes/appkit/metrics` (R371), same run |
| O4 | probe `Tests/probes/appkit/colors` (R372), same run |
| O5 | probe `Tests/probes/appkit/frames` (R373), same run |
| C1 | `Docs/spec/census/appkit-demand.md`, what real programs import |

Not a source, ever: Apple's compiled code taken apart, private headers extracted from it, the
old desktop tree, Cocotron-lineage code (ADR-161), GNUstep (LGPL), any GPL or LGPL program.
The Objective-C runtime's public introspection in a probe is allowed, and reports names,
superclasses and images, never method bodies.

## What Apple ships

1. AppKit's classes are loaded from
   `/System/Library/Frameworks/AppKit.framework/Versions/C/AppKit` (O2, `image`).
2. Apple's index lists 694 classes and 347 protocols for AppKit (D4). AppKit's image defines
   2571 classes, 902 of them with a leading underscore (O2, `class-count`); most of the rest
   are not documented either, and a name in a results file is no interface (ADR-991).
3. Not every class with an AppKit header is in AppKit's image (O2, `owner`; ADR-1005):
   - `UIFoundation`: `NSFont`, `NSFontDescriptor`, `NSLayoutManager`, `NSTextStorage`,
     `NSTextContainer`, `NSParagraphStyle`, `NSTextLayoutManager`, `NSTextContentStorage`,
     `NSTextAttachment`, `NSShadow`, `NSStringDrawingContext`, `NSDataAsset`, `NSTextList`,
     `NSTextTab`, `NSTextBlock`;
   - `CoreAutoLayout`: `NSLayoutConstraint`, `NSLayoutAnchor`, `NSLayoutDimension`, which
     programs bind from Foundation and not from AppKit (ADR-1005);
   - `CollectionViewCore`: `NSDiffableDataSourceSnapshot`;
   - AppKit itself: `NSColor`, `NSImage`, `NSCursor`, `NSPasteboard`, `NSWorkspace`,
     `NSRunningApplication`, `NSOpenPanel`, `NSSavePanel`, `NSPrintInfo`, `NSSpellChecker`,
     `NSAccessibilityElement`, `NSCollectionViewLayout`.
   Only these 31 were asked; the owner of every other documented class is asked before its
   phase. A process that uses AppKit has 327 system libraries loaded (O2, `loaded`).
4. A program reaches AppKit by `NSApplicationMain`, by `+[NSApplication sharedApplication]`,
   or through a nib or storyboard named in its `Info.plist` (D1, D2).
5. Since macOS 10.14 a view of a program linked on a current SDK is drawn into a layer, and
   the window's contents are a tree of layers (D1, "layer-backed"); O1 claim 34 saw the
   implicit transaction commit in a run-loop observer of order 2,000,000.

## Measured on macOS 26

Two runs stand behind this section: macOS 26.3 and macOS 26.6.2
(`Tests/probes/results/20270102T054741Z-Mac16,12-25G83-disk.txt`, both architectures with the same lines for
metrics, colours and menus). The target, 26.5, lies between them. Where they agree the number is taken.
Where they differ the tables use 26.6.2 and the difference is named. Window frames (O5) were
measured on 26.3 only.

The first run is `Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt`. The theme's
tables (ADR-1001) are made from the files' lines, not from this summary. Between the runs the
colours are the same; of the metrics only the sliders and the combo box changed.

### Controls (O3)

Intrinsic size (-1 is "no intrinsic size on that axis"), and first baseline from the top /
last baseline from the bottom, for the title "Button" in the system font of the size.
Alignment rectangle insets are 0 on all sides but where noted.

**Widths follow a rule** (26.6.2, `width`; every line with a title, 160 values on both
architectures): the title's own width, rounded up to a whole point, and a margin. A label rounds up to a
half point and adds nothing. So the theme holds margins, and CoreText gives the width.

| Margin | mini | small | regular | large |
|---|---|---|---|---|
| push button | 16 | 20 | 24 | 28 |
| checkbox | 16 | 18 | 22 | 24 |
| pop-up button | 32 | 40 | 48 | 56 |
| one segment | 14 | 18 | 20 | 24 |

An empty title does not follow it: push button 26, 30, 34, 38; checkbox 12, 14, 16, 18; pop-up button 35,
44, 52, 60; segment 16, 20, 24, 28.

| Control | mini | small | regular | large |
|---|---|---|---|---|
| push button | 46x16, 12/4 | 55x20, 14/6 | 65x24, 17/7 | 69x28, 19/9 |
| checkbox, radio button | 46x12, 9.5/2.5 | 53x14, 11/3 | 63x16, 13/3 | 65x18, 14/4 |
| label (insets left and right 2) | 29.5x11, 10/2 | 35x14, 11/3 | 40.5x16, 13/3 | 40.5x16, 13/3 |
| text field | -1x19, 13/6 | -1x22, 15/7 | -1x24, 17/7 | -1x24, 17/7 |
| search field | -1x16, 11/4 | -1x20, 14/6 | -1x24, 17/7 | -1x28, 19/5 |
| pop-up button | 62x16, 11.5/4.5 | 75x20, 13.5/6 | 89x24, 16.5/7 | 97x28, 19/9 |
| segmented, 3 segments | 134x16, 12/4 | 161x20, 14/6 | 185x24, 17/7 | 197x28, 19/9 |
| horizontal slider | -1x12 | -1x14 | -1x16 | -1x20 |
| vertical slider | 12x-1 | 14x-1 | 16x-1 | 20x-1 |
| combo box | -1x16, 10/2 | -1x20, 11/3 | -1x24, 13/3 | -1x28, 13/3 |
| stepper | 13x20 | 17x22 | 20x26 | 23x30 |
| switch | 54x24 | 54x24 | 54x24 | 54x24 |
| progress bar | -1x12 | -1x12 | -1x20 | -1x20 |

- A regular push button's title rectangle is 41 wide in a cell 65 wide: 12 on each side
  (`cell`). The other button styles, the fields, pickers and indicators are in the file.
- The system font is 9, 11, 13 and 13 points for the four sizes; at 13 points ascender
  12.5684, descender -2.74219, leading 0, cap height 9.15967. `systemFontSize` 13,
  `smallSystemFontSize` 11, `labelFontSize` 10. Menu, menu bar, message and title bar fonts
  are 13 points, tool tips and palette 11, control content 12. Text styles: large title 26,
  title 22, 17 and 15, headline, body 13, callout 12, subheadline 11, footnote and captions
  10 (`font`, `text-style`, `font-size`).
- Scroller width: 17 for regular and large in both styles; 13 for small and mini in the
  legacy style, 15 in the overlay style (`scroller`).
- On 26.3 every horizontal slider was 16 high and every vertical one 30 wide, and the combo
  box had the same sizes with other baselines (10/4, 12/6, 14/7, 17.5/9).
- **Drawn shapes** (26.6.2, `appkit/render`, aqua): a text field's corner radius is 5.6, a switch
  54x24 holds a knob 32x20 with radius 10 that is 2 from the edge, a slider's knob is 20x16 with
  radius 8, a progress bar is 8 high with radius 3.75. A push button, a segment and a box have no
  opaque edge outside a window, so the probe gives no edge or radius for them: not measured.
- **Accent colours** by setting number: 4 blue (0, 0.478, 1), 0 red (0.878, 0.220, 0.243), 1 orange
  (0.969, 0.510, 0.106), 2 yellow (1, 0.780, 0.149), 3 green (0.384, 0.729, 0.275), 5 purple (0.584, 0.239,
  0.588), 6 pink (0.969, 0.310, 0.620). Graphite (-1) is not
  measured: the probe gave the value as an argument, and one that begins with a dash was probably
  read as a name, so its process had the default blue.
- Not measured: controls in a
  window, pressed and focused states, table and outline rows, tab views, boxes, toolbars.

### Menus (26.6.2, `appkit/menus`)

- An item is 24 high, a separator 11, a section header 24; the menu adds 5 above and 5 below.
  An item with an image of 32 points is 38 high.
- A menu is as wide as its widest title, rounded up, and 32. A key equivalent "n" with command adds
  46, with shift 60, with all modifiers 87; a submenu 31; a state mark 8; each
  indentation level 12; an image of 16 points 22, of 32 points 38.
- The menu font is 13 points. `menuBarHeight` is 0 for any menu but the main menu; for the main menu
  it was 39 on a screen whose safe area is 38 at the top, and the screen's visible frame leaves the
  same 39 (33 and 32 on the other Mac). So the bar there is the safe area and one point. A screen
  without a camera housing is not measured.

### Window frames and screens (O5)

| Style | Title bar height | Buttons (in the window, from its bottom left, 400x300 content) |
|---|---|---|
| titled; with close, miniaturize, resize; unified | 32 | 14x14 at x 9, 32, 55, y 309: 9 from the top and left, 23 apart |
| full-size content view | 0 added; layout rectangle 32 shorter | the same, inside the content |
| utility | 24 | 10x10 at x 8, 25, 42, y 306 |
| HUD | 19; content layout rectangle 295 high | close only, 14x14 at x 8 |
| borderless | 0 | none |

- A frame adds nothing at the left, right and bottom of the content in any style.
- `minSize` is 0 wide and the title bar high; `minFrameWidthWithTitle:` for "Window" is
  125.8 titled and 99.728 utility.
- A titled window can become key and not main by default in this probe (it made panels);
  utility and HUD panels are at level 3. A borderless window has no shadow and cannot
  become key.
- Cascading moves a window 29 right and 29 down.
- Levels: normal 0, floating, submenu and torn-off menu 3, modal panel 8, main menu 24,
  status 25, pop-up menu 101, screen saver 1000.
- The screen was 1512x982 at scale 2, 120 frames a second at most, safe area 32 at the top.
  Its visible frame leaves 33 at the top and 59 at the bottom (the Dock was at the bottom).
  The status bar's thickness is 22.
- Not measured: corner radii, shadow extents, resize zones, toolbar heights, the look of
  key and main state. None of these has public API that gives a number; they need a probe
  that draws a window of ours into a bitmap and prints edges.

### Colours (O4)

65 lines for each of aqua, dark aqua and their two high-contrast forms: 57 system colours,
2 alternating row colours, 6 derived forms of the accent colour, as sRGB components. The Mac
had no accent or highlight colour set by the user, so these are the default (multicolour)
accent. `scrubberTexturedBackgroundColor` has no sRGB form (it is a pattern). Examples, aqua
then dark aqua:

| Colour | aqua (r, g, b, a) | dark aqua |
|---|---|---|
| `labelColor` | 0, 0, 0, 0.84706 | 1, 1, 1, 0.84706 |
| `separatorColor` | 0, 0, 0, 0.09804 | 1, 1, 1, 0.09804 |
| `windowBackgroundColor`, `controlBackgroundColor`, `textBackgroundColor` | 1, 1, 1, 1 | 0.11765, 0.11765, 0.11765, 1 |
| `controlAccentColor` | 0, 0.47843, 1, 1 | 0, 0.47843, 1, 1 |
| `selectedContentBackgroundColor` | 0, 0.39216, 0.88235, 1 | 0, 0.34902, 0.81961, 1 |
| `systemBlueColor` | 0, 0.53333, 1, 1 | 0, 0.56863, 1, 1 |
| `systemRedColor` | 1, 0.21961, 0.23529, 1 | 1, 0.25882, 0.27059, 1 |

- The accent colour pressed is 0, 0.36078, 0.84314; deep pressed and rollover 0, 0.27059,
  0.71765; disabled is the accent with alpha 0.35 (aqua, `derived`).
- Not measured: the other accent colours (the probe changes no setting), vibrant
  appearances, colours in their own colour spaces before conversion to sRGB.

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
  `pending-probe` (no probe written yet).
- **Exceptions from program code** (ADR-1006; measured on 26.6.2, `appkit/exceptions`). One raised in
  `sendEvent:`, a timer, a delayed perform or a run loop observer comes out of the loop's turn: `-run`
  catches it, calls `-reportException:` and goes on. The timer or observer that raised
  is not called again, a repeating timer neither. `sendAction:to:from:` lets an exception through to its
  caller. One raised in a view's `layout`, or in a block on the main queue, ends the program.
  `NSApplicationCrashOnExceptions` given as an argument changed nothing. AppKit's own callbacks
  (the connection's source and timer, the commit observer) must not die with a program's
  exception, so each has a guard at its top: it reports what came from an event and ends the
  program for what came from layout or display.
- **Termination**: `terminate:` asks the delegate and documents, posts
  `NSApplicationWillTerminateNotification`, and calls `exit`.

### Events

- One `NSEvent` wraps one server event, or one made by the program. Types, modifier flags and
  key codes have the values of the public headers; the server's are already equal to them.
- **Coordinates** (ADR-994). The server counts whole points from the top left of the main
  display, y down. AppKit counts from the bottom left of the primary screen, y up, in
  fractions. `src/server` converts, with the primary screen's height; nothing else knows the
  server's direction. `src/server/convert` holds it, with the event types and the scroll
  phases, whose bits are numbered differently by the device and by `NSEventPhase`.
- **The queue** is `src/core/eventqueue`. It joins moves, drags and scrolls by the window
  server's own rule (`ws_router.h`), so a slow program sees the same whichever queue its
  events waited in. `discardEventsMatchingMask:beforeEvent:` goes by the order of arrival
  and not by the time stamp, which a program may set as it likes; what macOS goes by is not
  measured. Clicks are counted by the server alone.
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
  title bar heights and button places are measured (O5); corner radius and resize zones
  are not and its pictures are ours (see "The look").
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
  programs linked on a current SDK (claim 5).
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

**`NSFont` and `CTFont` are one object** (agreed with CoreText; macOS 26.6.2, `appkit/fontbridge`).
CoreText reads its own objects and sends no message to an `NSFont` (shown for `CTFontGetSize` and
`CTFontGetAscent`). So every `NSFont` UIFoundation gives out is an object CoreText made, of the class
that UIFoundation registers for `CTFont`'s type when it loads; macOS calls it `NSCTFont`. An
`NSFont` subclass that a program only allocates cannot be read by CoreText's functions, there as here.
Fonts made before UIFoundation was loaded keep their class, as on macOS. CoreText must then not give one
of them, from a cache, for a font asked for later: on macOS `systemFontOfSize:` ends the program in that
order, and we do not copy that.
UIFoundation registers both classes once, when it loads, through one private CoreText call that also empties
CoreText's caches (CoreText's phase 1b, not written yet; waits for `CGFont`). The classes have no
instance variables, because CoreFoundation allocates the objects with CoreText's bytes in them.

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
  measured numbers (O3).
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
  prints the archive's keys and classes (a probe request not written yet). Nothing is read out of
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
- **Measured numbers sit in one table per release.** Control sizes, insets, baselines,
  frame heights and colours differ between releases of macOS: a run on 27.3.1 gave other
  numbers than 26.3 for about 400 lines of `appkit/metrics` (a regular push button 64.5 wide
  and not 65, a stepper 24 high and not 26) and for two colours. So the theme reads every
  such number from one table, named for the release it was measured on, and no number stands
  in a class. The table of our target is filled from the 26.3 file and a later 26.5 run only;
  results of another release are leads and fill nothing.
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
| A6 nibs and bundles | `NSNib`, `NSBundle` additions, `NSApplicationMain`, `initWithCoder:` of all classes so far, storyboards, `NSUserInterfaceItemIdentification`, state restoration's coding | F 4, F 6; a probe of nib archives |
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

### The order after the import counts

Accepted as the plan by the coordinating session on 2027-01-02: where this table and the one
above differ, this one holds. It keeps the owner's decisions (TextKit 1 first, the menu bar a
program of its own). It comes from the counts of `Docs/spec/census/appkit-demand.md`, measured on
macOS 26.6.2 (74 programs).

What moves, and why it can:

| Step | Contains | Moved from | Needs | Count (of 74) |
|---|---|---|---|---|
| A1 | as above, and `NSApplicationMain` for a program without a main nib, `NSBeep` as a call that is there (sound comes with the audio work) | A6 | as A1 | `NSApplicationMain` 44, `NSBeep` 34 |
| A2, A3, A4 | unchanged | | | |
| A4b alerts | `NSPanel`, modal sessions, sheets, `NSAlert` with its standard layout, `NSHelpManager`'s entry points | A10 | A4 only: an alert is buttons, labels and an image in a panel | `NSAlert` 52, `NSPanel` 32 |
| A3w workspace | `NSWorkspace`: open a URL or file, open an application with `NSWorkspaceOpenConfiguration`, the running applications and `NSRunningApplication` of others, its notification centre, icons for files, file kinds; `NSApplication`'s check-in | A10 and S2 | A2 for icons; CoreServices' phases C5 to C7 (types, open, running list); the server's word on who is in front. Starts when those are on `main`, and waits for no AppKit phase after A3 | `NSWorkspace` 56, `NSRunningApplication` 23 |
| A5, S1, A6, A7, A8, A9 | unchanged | | | |
| A10a open and save | `NSOpenPanel`, `NSSavePanel` and the service that runs them | A10 | A7 to A9 (the file list is an outline view with a text field and scrolling); F 4, F 11 | 38, 36 |
| A10b documents and the other panels | `NSDocument`, `NSDocumentController`, `NSColorPanel`, `NSFontPanel`, printing panels' entry points | A10 | A10a; F 7 | `NSDocument` 15, `NSColorPanel` 11 |
| A11 to A13, S2, S3 | unchanged; S2 now needs A3w, not A10 | | | |

The open and save panels cannot come before A9 without a second, smaller file list that
would be thrown away afterwards, so they stay behind the data views and only lose the
documents in front of them. A7 to A9 are the longest stretch; if programs wait on the panels
then, the answer is more hands on A7 to A9, not a stand-in panel.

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
- The image test of phase A1 raises an exception from an event handler and from a
  timer, and checks after each that the loop still takes events, that the commit observer still
  runs, and that `-reportException:` saw it; and one from a view's layout in a child process
  (from phase A3), which must end as on a Mac.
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
3. The image of each documented class beyond the 31 asked (R370 answered for those), and a
   run on 26.5 of all four probes.
4. What R371 to R373 did not ask: widths against titles and menus (R371 extended, R374),
   drawn edges, corner radii, states and accent colours (R375), rows, toolbars, shadows (see "Measured on macOS 26.3").
5. Menus: who owns the bar, item metrics, tracking event order (R374, not written).
6. Modal sessions, sheets and tracking loops: event and notification order (no probe
   written).
7. Nib archive keys and the compact container (no probe written).
11. The class of a `CTFont` once UIFoundation is loaded, and of `NSFont`'s objects (R376).
8. A census of the AppKit classes that real programs import, by name (R377):
   the files in `Docs/spec/census` have only counts for AppKit.
9. Key release after an application switch, secure input, the pointer's pictures: open in
   `Docs/spec/windowserver.md`, needed by A1, A8 and A3.
10. Standard animation durations and curves: no probe designed yet.
