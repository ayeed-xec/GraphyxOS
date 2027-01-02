<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Census: what programs ask of AppKit

What AppKit exports, and which of it real programs use, so that the phases of
`Docs/spec/AppKit.md` follow need and not the alphabet. This file says for every number
where it comes from. A rank that no measurement stands behind is marked "not measured".

## What AppKit offers

From Apple's public documentation index, counted by `forge parity` in
`Docs/spec/parity/appkit.md` (snapshot 2026-12-10):

| Kind | Count |
|---|---:|
| classes | 694 |
| protocols | 347 |
| methods | 9463 |
| properties | 10309 |
| initialisers | 1368 |
| functions | 141 |
| global variables and constants (notification names among them) | 2856 |
| enumerations, with 3683 cases | 740 |
| structures | 429 |

AppKit's image on macOS 26.3 defines 2571 Objective-C classes, 902 with a leading underscore;
204 of the others are direct subclasses of `NSView` and 660 of `NSObject` (probe `appkit/classes`,
R370, `Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt`). Most are not documented.
The probe `appkit/classes` gives their names, superclasses and images; the exported functions and constants by name need a
reader of the framework's text-based stub in the SDK, for which no probe is written. Not measured
yet.

## What programs import

| Program | AppKit symbols | of them classes | Source |
|---|---:|---:|---|
| Keynote 14.4 | 648 | 181 | `com-apple-iwork-keynote-demand.md` |
| Gemini for macOS | 332 (51 Swift) | 106 | `com-google-geminimacos-demand.md` |
| Firefox | not counted; 14 classes named | | `firefox-seed.md` |

Both generated files list a provider's symbols by the alphabet and stop at 200 names, so
for AppKit they show functions and constants only: no class name of the 181 and 106 is in
them. Firefox's seed names `NSApplication`, `NSWindow`, `NSView`, `NSEvent`, `NSDraggingItem`,
`NSPasteboard`, `NSCursor`, `NSImage`, `NSSavePanel`, `NSRunningApplication`, `NSWorkspace`,
`NSScroller`, `NSColor` and `NSMenu`.

So one thing is measured: a large document program needs about a quarter of AppKit's
classes (181 of 694), and a small Swift program about a seventh (106). Which ones is not
measured. R377 asks for it: the class, function and constant names that a set of programs
imports from AppKit, whole, with the count of programs for each name.

## Measured: what 74 programs import (R377)

macOS 26.6.2, `Tests/probes/results/20270102T054741Z-Mac16,12-25G83-disk.txt`, `appkit/imports`. The probe read
98 programs under `/Applications` and `/System/Applications`; 74 import from AppKit, 1424 distinct
names: 310 classes and 1114 other symbols. 110 classes are imported by ten programs or more, 75 by one
only. They are the programs of one Mac, most of them Apple's. The 80 most imported classes:

| Programs (of 74) | Classes |
|---:|---|
| 56 | `NSWorkspace` |
| 55 | `NSColor` |
| 54 | `NSView` |
| 52 | `NSAlert`, `NSApplication` |
| 51 | `NSImage` |
| 50 | `NSFont`, `NSMenuItem` |
| 49 | `NSViewController`, `NSWindow` |
| 48 | `NSWindowController` |
| 47 | `NSMenu`, `NSMutableParagraphStyle` |
| 45 | `NSScreen` |
| 44 | `NSEvent` |
| 43 | `NSButton` |
| 42 | `NSBezierPath`, `NSTextField` |
| 41 | `NSImageView` |
| 38 | `NSOpenPanel`, `NSParagraphStyle` |
| 37 | `NSAppearance`, `NSGraphicsContext` |
| 36 | `NSCursor`, `NSSavePanel`, `NSTextView` |
| 35 | `NSAnimationContext`, `NSPasteboard`, `NSToolbarItem` |
| 34 | `NSToolbar` |
| 32 | `NSPanel`, `NSScrollView`, `NSTrackingArea` |
| 31 | `NSPopUpButton`, `NSTableView` |
| 29 | `NSPrintInfo`, `NSStackView`, `NSVisualEffectView` |
| 28 | `NSBitmapImageRep`, `NSButtonCell`, `NSTableCellView`, `NSTouchBar` |
| 27 | `NSSegmentedControl` |
| 26 | `NSFontManager`, `NSPrintOperation`, `NSProgressIndicator`, `NSScroller`, `NSTextAttachment`, `NSTextFieldCell` |
| 25 | `NSColorSpace`, `NSCustomTouchBarItem`, `NSTextContainer` |
| 24 | `NSOutlineView`, `NSShadow` |
| 23 | `NSClipView`, `NSImageSymbolConfiguration`, `NSRunningApplication`, `NSSplitViewController` |
| 22 | `NSLayoutManager`, `NSPopUpButtonCell`, `NSSearchField`, `NSSplitView` |
| 21 | `NSBox`, `NSCell`, `NSCollectionViewItem`, `NSControl`, `NSPopover`, `NSSplitViewItem`, `NSTableRowView` |
| 20 | `NSHelpManager`, `NSNib`, `NSTableColumn`, `NSWorkspaceOpenConfiguration` |
| 19 | `NSDocumentController`, `NSGradient`, `NSPasteboardItem`, `NSResponder`, `NSTextStorage` |
| 18 | `NSClickGestureRecognizer` |
| 17 | `NSCollectionView` |

Most imported other symbols: `NSApp` (59), `NSFontAttributeName` (55),
`NSForegroundColorAttributeName` (54), `NSParagraphStyleAttributeName` (49), `NSApplicationMain` (44),
`NSBeep` (34), `NSAppearanceNameDarkAqua` (32).

What follows for the phases (the order in `Docs/spec/AppKit.md` has it):

- `NSWorkspace` is the most imported class (56), and `NSRunningApplication` has 23.
- `NSAlert` (52) stands with `NSWindow` (49); `NSOpenPanel` has 38 and `NSSavePanel` 36.
- `NSImage` (51), `NSFont` (50), `NSBezierPath` (42) and the paragraph styles (47, 38) confirm A2
  directly after A1; `NSViewController` (49) and `NSWindowController` (48) confirm A3.
- No program imports `NSLayoutConstraint` or `NSLayoutAnchor` from AppKit: they bind them from
  Foundation (ADR-1005).

An earlier run on macOS 27.3.1 gave nearly the same order.

## The rank judged before the count

Kept for the record; the count above replaces it. This order was a judgement from the documentation's structure (what a program
cannot start without comes first; what every window contains next) and from the 14 names
above. It is replaced by counts when R377 has them, and the phases are reordered then if
they disagree.

| Rank | Classes | Phase |
|---|---|---|
| 1 | `NSApplication`, `NSResponder`, `NSEvent`, `NSWindow`, `NSScreen`, `NSColor`, `NSPasteboard`, `NSRunningApplication` | A1 |
| 2 | `NSGraphicsContext`, `NSBezierPath`, `NSImage`, `NSBitmapImageRep`, `NSFont`, `NSFontDescriptor`, `NSColorSpace`, `NSGradient`, `NSShadow`, string drawing | A2 |
| 3 | `NSView`, `NSCursor`, `NSTrackingArea`, `NSWindowController`, `NSViewController`, `NSAnimationContext` | A3 |
| 4 | `NSAppearance`, `NSControl`, `NSCell`, `NSButton`, `NSTextField`, `NSImageView`, `NSBox`, `NSProgressIndicator`, `NSSlider`, `NSSegmentedControl`, `NSStepper` | A4 |
| 5 | `NSMenu`, `NSMenuItem`, `NSPopUpButton`, `NSStatusBar`, `NSStatusItem` | A5 |
| 6 | `NSNib`, `NSStoryboard`, `NSBundle` additions, `NSApplicationMain` | A6 |
| 7 | `NSLayoutConstraint`, `NSLayoutAnchor`, `NSLayoutGuide`, `NSStackView`, `NSScrollView`, `NSClipView`, `NSScroller`, `NSSplitView`, `NSTabView` | A7 |
| 8 | `NSTextView`, `NSTextStorage`, `NSLayoutManager`, `NSTextContainer`, `NSParagraphStyle`, `NSTextInputContext`, `NSSecureTextField`, `NSSearchField` | A8 |
| 9 | `NSTableView`, `NSOutlineView`, `NSCollectionView`, `NSArrayController` | A9 |
| 10 | `NSAlert`, `NSPanel`, `NSOpenPanel`, `NSSavePanel`, `NSDocument`, `NSDocumentController`, `NSWorkspace` | A10 |
| 11 | `NSDraggingItem`, `NSDraggingSession`, services | A11 |
| 12 | `NSToolbar`, `NSPopover`, `NSVisualEffectView`, window tabs, full screen | A12 |

A web browser and a game draw their own contents and need ranks 1 to 3, 5, 10 and 11 far more
than 4 and 7 to 9; Firefox's 14 names show that. So the pasteboard's client, cursors, drag
and the save panel are not pushed later than their rank here for the sake of controls.
