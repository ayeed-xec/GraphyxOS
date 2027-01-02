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

## Lead from a newer release: what 78 programs import (R377)

Not a measurement of our target. The Mac was updated between two rounds, so this run is of
macOS 27.3.1 (`Tests/probes/results/20270101T203131Z-Mac15,6-26C91-disk.txt`,
`appkit/imports`). It stays a lead until the probe runs on macOS 26, and no phase is reordered
on it alone.

The probe read 107 programs under `/Applications` and `/System/Applications`; 78 import from
AppKit, 1531 distinct names: 313 classes and 1218 other symbols. 109 classes are imported by ten
programs or more, 72 by one only. The 80 most imported classes:

| Programs (of 78) | Classes |
|---:|---|
| 55 | `NSWorkspace` |
| 53 | `NSView` |
| 52 | `NSColor` |
| 51 | `NSApplication`, `NSImage` |
| 50 | `NSWindow` |
| 49 | `NSAlert` |
| 48 | `NSMenuItem` |
| 46 | `NSFont` |
| 45 | `NSMenu`, `NSViewController`, `NSWindowController` |
| 43 | `NSMutableParagraphStyle` |
| 42 | `NSEvent` |
| 41 | `NSButton`, `NSScreen`, `NSTextField` |
| 40 | `NSBezierPath` |
| 38 | `NSOpenPanel` |
| 37 | `NSImageView`, `NSParagraphStyle` |
| 36 | `NSTextView` |
| 35 | `NSCursor`, `NSGraphicsContext` |
| 34 | `NSAppearance`, `NSPasteboard`, `NSSavePanel`, `NSToolbarItem` |
| 32 | `NSAnimationContext`, `NSToolbar`, `NSTrackingArea` |
| 30 | `NSBitmapImageRep`, `NSPanel`, `NSPopUpButton` |
| 29 | `NSScrollView`, `NSTableView` |
| 27 | `NSButtonCell`, `NSPrintInfo`, `NSStackView`, `NSTableCellView`, `NSVisualEffectView` |
| 26 | `NSColorSpace`, `NSSegmentedControl`, `NSTextAttachment` |
| 25 | `NSTextFieldCell` |
| 24 | `NSImageSymbolConfiguration`, `NSPrintOperation`, `NSProgressIndicator`, `NSRunningApplication`, `NSScroller` |
| 23 | `NSFontManager`, `NSSplitViewController`, `NSTextContainer`, `NSTouchBar` |
| 22 | `NSClickGestureRecognizer`, `NSOutlineView` |
| 21 | `NSPopUpButtonCell`, `NSPopover`, `NSSplitViewItem` |
| 20 | `NSBox`, `NSClipView`, `NSCollectionViewItem`, `NSControl`, `NSCustomTouchBarItem`, `NSLayoutManager`, `NSPasteboardItem`, `NSSearchField`, `NSTableColumn` |
| 19 | `NSCell`, `NSResponder`, `NSShadow`, `NSSplitView`, `NSWorkspaceOpenConfiguration` |
| 18 | `NSDocumentController`, `NSGradient`, `NSHelpManager`, `NSTableRowView` |
| 17 | `NSNib`, `NSPressGestureRecognizer`, `NSTextStorage` |

Most imported other symbols: `NSApp` (61), `NSFontAttributeName` (52),
`NSForegroundColorAttributeName` (50), `NSParagraphStyleAttributeName` (45),
`NSApplicationMain` (41), `NSPasteboardTypeString` (34), `NSBeep` (30), `NSRectFill` (28).

What the lead says against the judged rank below:

- `NSWorkspace` is the most imported class (55) and `NSRunningApplication` has 24; the rank
  puts `NSWorkspace` in A10. Its small calls (open a URL, the running applications, the
  notification centre) are wanted long before documents are.
- `NSAlert` (49) and `NSOpenPanel` (38), `NSSavePanel` (34) stand far above rank 10.
- `NSImage` (51), `NSFont` (46), `NSBezierPath` (40) and the paragraph styles (43, 37) confirm
  A2 directly after A1.
- `NSViewController` and `NSWindowController` (45 each) confirm A3.
- `NSMenu` and `NSMenuItem` (45, 48) stand above every control; `NSButton` and `NSTextField`
  have 41 each.
- No program imports `NSLayoutConstraint` or `NSLayoutAnchor` from AppKit, and AppKit's load
  commands there hand on `UIFoundation`, `CollectionViewCore`, `ApplicationServices` and
  `Foundation`, but only load `CoreAutoLayout`. Which image programs bind the constraint
  classes through is asked by the probe's new `handed-on` lines.

## Rank used until R377 answers

Not measured for macOS 26 (the section above is a lead from a newer release). This order is a judgement from the documentation's structure (what a program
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
