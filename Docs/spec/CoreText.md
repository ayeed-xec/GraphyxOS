<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreText 26.5

The parity target is macOS 26.5's `CoreText.framework` on x86_64 and arm64: the
same public C API, the same CF types, the same results for the same font bytes.
This document is phase 0: design only. It adds no framework code. Phase 1 waits
for the owner's review of this document. The boundary with CoreGraphics in
"Boundaries" below was agreed in writing on 2027-01-01 (ADR-930, ADR-931).

R330 to R339 ran on a Mac with macOS 26.3 (25D125), arm64 and x86_64, on
2027-01-01; the answers are in
`Tests/probes/results/20270101T190506Z-Mac15,6-25D125-disk.txt`, and the
two architectures differ only in the last bits of sums. The parity target is
26.5, so a difference between the two releases would not show here. A claim
marked `measured` names the check that settled it. One marked `pending-probe`
has its answer in that file too, but the rule is not derived from it yet: each
phase does that for its own part. "Not measured" means that no probe asked.
Claims about file formats cite the public standard.

## What Apple documents

CoreText is a C framework over CoreFoundation and CoreGraphics (D1). Its objects
are CF types: `CTFont`, `CTFontDescriptor`, `CTFontCollection`, `CTLine`,
`CTRun`, `CTTypesetter`, `CTFramesetter`, `CTFrame`, `CTParagraphStyle`,
`CTTextTab`, `CTGlyphInfo`, `CTRunDelegate`, `CTRubyAnnotation`. The font
manager (`CTFontManager...`) is a set of functions without an object. Text comes
in as `CFAttributedString`; drawing goes out through a `CGContext`.

`CTFont` is documented as toll-free bridged with `NSFont`, and
`CTFontDescriptor` with `NSFontDescriptor` (D1). In a program without AppKit
both are plain CF objects, `__NSCFType`, as are all others but two:
`CTFontCollection` is an `NSCTFontCollection` and `CTRubyAnnotation` an
`NSCTRubyAnnotation` (measured, `coretext/library:class`). What they are once
AppKit is loaded is not measured. `NSFont` and the other text classes are in
`UIFoundation`'s image on macOS 26.3 (measured by the AppKit work), so that
framework needs the answer (`appkit/fontbridge`, R376, has not run).

Agreed with the AppKit work on 2027-01-01: CoreText owns the CF types, creates
every object, registers no Objective-C class and works without `UIFoundation`.
`UIFoundation` registers its classes for the two type IDs when it loads, keeps
no font data or widths of its own, and a cast in either direction is the same
pointer. Open until R376 answers: if `NSFont` objects turn out to be of a class
that CoreText did not create, CoreText sends such an object a short, fixed list
of messages, declared here and implemented there, as ADR-311 does.

A program that uses CoreText has these font libraries loaded (measured,
`coretext/library:image`): `FontServices.framework` and, in its directory,
`libFontParser.dylib` and `libXTFontStaticRegistryData.dylib`; and
`libFontRegistry.dylib` inside `ATS.framework`. Our parser is the
`FontServices` binary itself. No program in the census names any of them
(ADR-930).

## Sources

| Id | Source |
|---|---|
| D1 | Apple, Core Text, `https://developer.apple.com/documentation/coretext` and the pages of each type and function under it |
| D2 | Apple, Core Text Programming Guide, `https://developer.apple.com/library/archive/documentation/StringsTextFonts/Conceptual/CoreText_Programming/` |
| D3 | Apple, TrueType Reference Manual, `https://developer.apple.com/fonts/TrueType-Reference-Manual/` (the AAT tables: `morx`, `kerx`, `kern`, `trak`, `ankr`, `feat`, `just`, `bsln`, `opbd`, `prop`, `lcar`, `ltag`, `sbix`, `fvar`, `gvar`, `avar`) |
| D4 | Apple, Core Graphics, `https://developer.apple.com/documentation/coregraphics` (CGFont, CGPath, CGContext text calls) |
| S1 | ISO/IEC 14496-22 (Open Font Format), the same text as Microsoft's OpenType specification 1.9.1, `https://learn.microsoft.com/typography/opentype/spec/` |
| S2 | Adobe Technical Notes 5176 (CFF) and 5177 (Type 2 charstrings) |
| S3 | Unicode Standard Annex 9 (bidirectional algorithm), 14 (line breaking), 29 (text segmentation), 24 (scripts), 50 (vertical text), Technical Standard 51 (emoji), Unicode 17 |
| S4 | W3C, Portable Network Graphics, third edition (for `sbix` strikes) |
| C1 | `Docs/spec/census/com-apple-iwork-keynote-demand.md`: names Keynote 14.4 imports from CoreText (152) |
| C2 | `Docs/spec/census/com-google-geminimacos-demand.md`: names Gemini imports from CoreText (88) |
| M1 | Measured here: HarfBuzz 12.3.0 built and timed on Linux, see "Shaping" |

The probes are `Tests/probes/coretext/*` and the requests are R330 to R340 in
`Tests/probes/REQUESTS.md`. R330 to R339 have run; R340 has not.

The probes do not depend on Apple's fonts for numbers. `Tests/probes/coretext/testfont.h`
builds a small TrueType font in memory; the probe gives those bytes to macOS and
records what CoreText answers. Our host suites give the same bytes to our code,
so the two can be compared exactly (ADR-945). Apple's fonts are asked only for
names and for which font a call chose. No probe copies a table, an outline or a
set of metrics of an Apple font.

## Census

- `Docs/spec/CoreText-exports.md` lists the 327 functions and constants that the
  public documentation (D1) gives for macOS. Every name the probe asked for
  exists on 26.3 (measured, 343 names, `coretext/library:export`).
- `Docs/spec/census/coretext-demand.md` lists what two real programs import:
  171 distinct names, 69 in both (C1, C2).

What the demand says about order of work: fonts and descriptors first (45
`CTFont` and 11 `CTFontDescriptor` names), then lines and runs (15 and 12),
typesetter (8), framesetter and frame (7), the manager (6). Both programs use
`CTFontCreateWithGraphicsFont` or `CTFontCopyGraphicsFont`, `CTFontCopyTable`,
variation keys and `CTFontCopyDefaultCascadeListForLanguages`. Keynote also
uses ruby, run delegates, tab column terminators, vertical forms and the
downloadable-font matching keys.

## Boundaries

Agreed with the CoreGraphics work on 2027-01-01, by messages through the
coordinating session.

| Owner | Owns |
|---|---|
| FontParser (`libFontParser`, ours, ADR-930) | Reading font files: containers, table directory, every table below, outlines, variation instancing. No CF types, no CG types. |
| CoreGraphics | `CGFont` and all `CGFont...` calls (built on FontParser), `CGPath`, the text state of `CGContext`, `CGContextShowGlyphsAtPositions` and the other glyph drawing calls, rasterising, the cache of rasterised glyphs, antialiasing and pixel quantisation, PDF font embedding |
| CoreText | Glyph lookup policy, shaping, bidi, breaking, layout, every `CT...` object, descriptors and matching, the font registry, the cascade, shaping and layout caches, colour glyph composition, the fonts we ship and the name map |
| CoreFoundation | `CFAttributedString`, `CFString`, `CFCharacterSet`, run loop and notification centres |
| libicucore | Unicode properties, bidi (`ubidi`), break iterators (`ubrk`), script codes (`uscript`), locale matching |
| UIFoundation (the AppKit work) | `NSFont`, `NSFontDescriptor`, `NSParagraphStyle`, `NSAttributedString` drawing, `NSLayoutManager`, TextKit |

Rules of the boundary:

1. A `CGFont` wraps one parser face. The face is immutable, reference counted,
   safe on any thread and has a stable 64-bit identity for cache keys.
   CoreGraphics offers two SPI calls (names are its choice): make a `CGFont`
   from a face, and get the face of a `CGFont`. `CTFontCopyGraphicsFont` and
   `CTFontCreateWithGraphicsFont` use them. A file is parsed once.
2. CoreText draws only through public CoreGraphics calls.
3. Colour glyphs are composed by CoreText: `COLR` layers as filled paths,
   `sbix` strikes as images through `CGImage`. `CGContextShowGlyphsAtPositions`
   draws outlines only. Whether macOS draws colour glyphs from the CoreGraphics
   call is not measured.
4. Positions handed to CoreGraphics are fractional. CoreGraphics alone decides
   how they meet pixels.
5. `Frameworks/CoreText/src/CTFont.c` and `include/CoreText/CoreText.h` as they
   are on `main` (a 5x7 bitmap face drawn through `System/surface.h`) are
   removed in phase 1b (ADR-944). Nothing in CoreGraphics calls `CTFont...`.
   CoreGraphics' first pull request moves the prototype `CoreGraphics.h` that
   the old `CTFont.c` includes to the archive, and either pull request can
   merge first.

What CoreGraphics set as conditions, and we accept:

1. The parser gives the same bytes of result on arm64 and x86_64: no fast-math
   and no floating-point contraction in its build, because glyph pixels come
   from its numbers. A host suite compares outline and advance results of both
   architectures bit for bit.
2. Outlines are doubles in font units through the sink, and the parser
   allocates nothing per glyph.
3. The parser gives everything public `CGFont` needs: raw table bytes and the
   tag list, units per em, ascent, descent, leading, cap height, x height, the
   font box, italic angle, stem V, glyph count, advances and boxes by glyph,
   glyph name to glyph and back, PostScript and full name, variation axes and
   the current values.
4. The face has retain and release as plain C functions and the 64-bit
   identity. CoreGraphics' glyph cache key is (identity, size and matrix,
   subpixel position, glyph).
5. CoreGraphics' header `CoreGraphics/private/CGFontPrivate.h` declares
   `CGFontCreateWithParserFace(face)` and `CGFontGetParserFace(font)`; the
   second returns a borrowed face that lives as long as the font.

Order between the two works: CoreGraphics' first pull request installs all
public Quartz 2D headers (with `CGFont.h`) and implements geometry, transforms,
paths, colours and a context with fills, strokes, clips and state. `CGFont` and
glyph drawing are its second, and wait for our parser on `main`. So the parser
is our phase 1 and holds nothing that waits for CoreGraphics.
`CGContextDrawImage` is CoreGraphics' phase 5 and PNG decoding its phase 6, so
`sbix` follows those; `COLR` as filled paths works from its first.

## Font files

### What is read

| Container | Phase | Source |
|---|---|---|
| TrueType (`0x00010000`, `true`) with `glyf` | 1 | S1, D3 |
| OpenType with `CFF ` (`OTTO`) | 1 | S1, S2 |
| OpenType with `CFF2` | 1 | S1 |
| Collections (`ttcf`, versions 1.0 and 2.0) | 1 | S1 |
| Data-fork resource files (`.dfont`) holding `sfnt` resources | 4 | not planned before the font manager; format source to be named then |
| Type 1, bitmap-only `NFNT`, WOFF, WOFF2 | not planned | whether macOS 26.5 CoreText accepts them is not measured |

| Table | Use | Phase |
|---|---|---|
| `head`, `hhea`, `maxp`, `OS/2`, `post`, `name` | metrics, names, traits, glyph names | 1 |
| `cmap` formats 0, 4, 6, 10, 12, 13, 14 | characters to glyphs, variation selectors | 1 |
| `hmtx`, `vhea`, `vmtx`, `VORG` | advances, vertical origin; `VORG` only with `CFF ` and `CFF2`, as OpenType says | 1 |
| `loca`, `glyf` (simple and composite) | outlines | 1 |
| `CFF `, `CFF2` (Type 2 charstrings, subroutines, `seac` not in CFF2) | outlines | 1 |
| `fvar`, `avar`, `gvar`, `HVAR`, `VVAR`, `MVAR`, `STAT`, item variation stores | variable fonts | 1 (axes, instances, advances, outlines) |
| `kern` (versions 0 and 1) | kerning when there is no `GPOS` or `kerx` | 2, through the shaper |
| `GDEF`, `GSUB`, `GPOS`, `BASE`, `JSTF` | OpenType layout | 2, through the shaper |
| `morx`, `kerx`, `trak`, `ankr`, `feat`, `ltag`, `bsln`, `opbd`, `prop`, `lcar`, `just` | AAT layout | 2 (`morx`, `kerx`, `trak`, `ankr`, `feat` through the shaper; the rest ours) |
| `COLR` (versions 0 and 1), `CPAL` | colour layers | 5 |
| `sbix` | colour bitmaps (PNG) | 5 |
| `SVG `, `CBDT`/`CBLC`, `EBDT`/`EBLC`/`EBSC` | none | not planned; whether macOS draws them is not measured |
| `fpgm`, `prep`, `cvt `, `gasp`, `hdmx`, `LTSH`, `VDMX` | never read: no hinting (ADR-934) | |
| `meta`, `DSIG`, `MATH` | `meta` for design and supported languages in 4; the others are passed through `CTFontCopyTable` only | |

`CTFontCopyTable` and `CTFontCopyAvailableTables` give any table as bytes,
whether we read it or not.

### Rules for untrusted bytes (ADR-932)

A font file is hostile input. It reaches us from documents, web pages and mail.

1. One reader type: a pointer, a length and an offset. Every read checks the
   range first; a read outside gives a failure, never a value. No pointer
   arithmetic outside the reader.
2. All arithmetic on offsets and counts is checked for overflow, in 64 bits.
3. No allocation whose size a file chooses without a cap. Every cap is in one
   table in the source, with a test at the cap and one above it. First values:
   tables in a directory 512; faces in a collection 4096; glyphs 65535 (the
   format's own limit); points in a glyph 65536; composite
   depth 8 and composite components 4096 in all; deltas of one glyph
   16 777 216; regions of a variation store 4096; stem hints 192; a CFF DICT
   16 KiB (the largest of 1893 real faces has 193 bytes; CFF2 blends need a few
   thousand); the name of a glyph 255 bytes; CFF subroutine depth 10 (S2);
   CFF stack 513 for CFF2 and 48 for CFF (S2, S1); charstring operators per
   glyph 1 000 000; variation axes 64; name records 4096; a file 512 MiB.
4. No recursion that a file can deepen without a counter. Composite glyphs,
   CFF subroutines, `COLR` version 1 paint graphs (depth 64, and a visited set
   against cycles) and lookups all carry a depth.
5. Work is bounded too, by the limits on points, components, deltas and
   operators above. What a glyph asks for does not depend on how large a list
   in the file is: how much each region of a variation store counts is worked
   out once for a place, and glyph names are found through an index made at
   the first question. An outline is sent only when all of it is sound, so a
   damaged glyph sends nothing.
6. A table that fails a check is treated as absent. The face still loads when
   the tables every face needs are sound (`head`, `hhea`, `maxp`, `cmap`, and
   `hmtx`; an outline table is not required). A face that fails those is
   refused whole. macOS refuses the same of the files that were asked
   (measured, `coretext/font:descriptor-from-data`): no bytes, 64 bytes of
   anything, a font cut in half or after its header, an unknown version tag. A
   wrong table checksum is accepted by both.
7. Table bytes are never modified and never trusted twice: a value used for a
   bound is read once and kept.
8. Fuzzing: one fuzz target per entry (open a file, each table reader, glyph
   outline, charstring interpreter, variation instancing, `COLR` walk), with
   ASan and UBSan, 24 hours each without a finding before the merge, 60 seconds
   on each push and every night, as ADR-539 sets for parsers. The corpus starts
   from the test font's variants and the structure-aware mutator of the builder. The
   hours run and are counted by `fuzz.yml` (ADR-881), nine targets named `font_*`
   of two entries each.
9. The vendored shaper has its own checks for `GSUB`, `GPOS`, `GDEF`, `morx`,
   `kerx`; it is fuzzed here as well, through our entry, under the same rule.

### Outlines and hinting

- Outlines leave the parser through a sink of five calls: move, line, quadratic,
  cubic, close. Coordinates are in font units as doubles, or scaled by the
  caller's matrix. TrueType quadratics stay quadratic; CFF cubics stay cubic.
  `CTFontCreatePathForGlyph` gives the same: quadratic elements for a TrueType
  glyph, and no path for an empty glyph or one that does not exist (measured,
  `coretext/outline:element`, `coretext/outline:path`).
- No hinting. TrueType instructions are never run and CFF hints are parsed and
  dropped. Advances scale linearly: `advance * size / unitsPerEm`, not rounded.
  On macOS paths and advances of the test font scale linearly at fractional
  sizes too (measured, `coretext/outline:element`, `coretext/font:advance`).
  The test font holds no instructions, so whether macOS runs those of a font
  that has them is not measured (ADR-934).
- Synthetic styles: a matrix on the font (`CTFontGetMatrix`) gives oblique.
  Whether macOS synthesises bold, and how wide, is not measured; we do not
  synthesise bold until it is.

### What the parser does where the formats leave a choice

None of these is measured on macOS, except where a probe is named. The parser's
answers for the test font were compared with the Mac's, glyph by glyph, at 1000
and 2048 units per em, with and without `vmtx`, and five sizes: every path
element and glyph box is equal, every horizontal advance too. Vertical layout
differs in the two ways given under "What `CTFont` adds".

- A font with both `glyf` and `CFF ` uses the one its first tag stands for.
- A charstring unit is a font unit, whatever scale `FontMatrix` has: fonts with
  an em other than 1000 and the matrix 0.001 are common. The matrix' slant and
  the scale of one font of a CID array against the first are kept.
- A TrueType glyph stands where the left side bearing of `hmtx` puts it, not
  where its coordinates do.
- The glyph box is that of all points, control points too.
- Ascent, descent and leading are those of `hhea`; those of `OS/2` only when
  all three are 0 (`coretext/font:metrics`).
- The stem width is `StdVW` for a CFF font and 0 for the others.
- An advance that a variation makes negative is 0.
- `avar` version 2, `VARC` and `.dfont` files are not read. A `cmap` with only
  formats 2 or 8 is not either, and the font is refused.
- A contour of one point draws nothing.

### What `CTFont` adds to the parser's numbers

All measured (`coretext/font`), and work for phase 1b, above the parser:

- Ascent, descent, leading and the y of the font's box are first rounded to
  1/65536 of an em: 800 of 1000 units at size 1000 is 800.0030517578125. The
  underline, cap height, x-height and the x of the box are not.
- Of several character maps the one used is, best first, 3.10, 0.4 and 0.6, 3.1,
  0.3 to 0.0, 3.0, 1.0. That a symbol map (3.0) comes after the Unicode ones is
  `pending-probe` (`coretext/encodings:map`); HarfBuzz takes it first.
- The vertical origin stands over half the advance in whole font units, rounded
  towards 0: 614 for an advance of 1229.
- The space has its horizontal advance as its vertical one, and no vertical
  translation, with or without `vmtx`. Whether that goes by the character or by
  the empty outline is not measured.
- A font without glyph names gives `gid5` for glyph 5 and `.notdef` for glyph 0;
  asking such a font for a glyph by any name gives 0.
- Tab, line feed and return have the glyph of the space.
- A weight class from 100 to 900 in steps of 100 is a weight trait of -0.6, -0.4,
  -0.23, 0, 0.2, 0.3, 0.4, 0.6 and 0.8; the other classes asked lie between
  (`coretext/font:traits`). A width class is 0.1 a step from 5.

### Variable fonts

`fvar` gives axes and named instances; `avar` maps coordinates (version 1; version
2 when a font needs it); `gvar` and CFF2 blend give outlines; `HVAR`, `VVAR`,
`MVAR` give metrics. An instance is a face of its own with the same file bytes
and a coordinate vector; its identity includes the vector.
`CTFontCopyVariationAxes`, `CTFontCopyVariation`, `kCTFontVariationAttribute`
and `CGFontCreateCopyWithVariations` all use it.

## Shaping

Shaping turns a run of characters in one font, script, language and direction
into glyphs with positions and a map back to the characters.

### Decision (ADR-933)

We vendor HarfBuzz 12.3.0 and put it behind an interface of our own. We do not
write a shaper.

The licence, read in the tag's `COPYING` on 2027-01-01: "HarfBuzz is licensed
under the so-called "Old MIT" license". The text grants use, copy, modify and
distribute "without written agreement and without license or royalty fees",
with the condition that the copyright notice and two paragraphs (a disclaimer
of damages and of warranty) appear in all copies. It has no copyleft term and
no advertising clause. One directory, `src/ms-use`, is under the MIT licence.
The Unicode data notice is the Unicode licence, which the tree already accepts.
No file under `src` names the GPL or LGPL (searched). This passes the rule "no
GPL or LGPL; permissive code with an ADR, a VENDORS entry and its licence".

Measured (M1), HarfBuzz 12.3.0, clang 18, x86-64 Linux, Xeon 2.1 GHz, one thread:

| What | Result |
|---|---|
| Source under `src` | 168 207 lines of C++ |
| Build, one translation unit, `-O2` | 34 s |
| Code size, everything, `-O2` | 1 160 472 bytes of text |
| Code size, `-Os`, without fallback, paint, draw, CFF, colour, math, names | 585 156 bytes of text |
| Needs from outside | libc, libm, pthread mutexes. No C++ runtime library, no exceptions, no RTTI |
| Latin (Roboto, a book of 88 723 characters, kerning and ligatures) | 92 ns a glyph, 10.9 million characters a second |
| Latin, single words (12 391 words) | 139 ns a glyph |
| Arabic (Amiri, a book) | 734 ns a glyph, 1.4 million characters a second |
| Urdu Nastaliq (Noto Nastaliq Urdu) | 837 ns a glyph |

Our own shaper has no numbers, because it does not exist. What it would need is
known: an engine for `GSUB` and `GPOS`; script rules for Arabic, Hebrew, Thai,
Hangul, nine Indic scripts, Khmer, Myanmar and the Universal Shaping Engine; an
AAT engine for `morx` and `kerx`; and years of corrections against real fonts.
HarfBuzz has those corrections; it shapes text in Chrome, Firefox, Android and
LibreOffice. A shaper that is wrong for one script makes that language
unreadable, and no suite of ours would find it before a user does.

The cost we accept: 0.6 to 1.2 MB of code; C++ inside a C framework (built
with no runtime library, hidden symbols, linked statically, so no `hb_` name is
exported); and results that are HarfBuzz's where macOS differs. Where a probe
shows a difference that programs can see, we change what we pass in (features,
script, language, cluster level) or correct the result in our layer; we do not
edit the vendored tree (patches go through `Manifests/`, and each needs a
probe result).

### How it is used

- HarfBuzz reads no file. It asks our parser for table bytes (`GSUB`, `GPOS`,
  `GDEF`, `morx`, `kerx`, `kern`, `trak`, `ankr`, `feat`, `BASE`) and asks our
  font functions for the glyph of a character, advances and origins. One
  source answers `cmap` and metrics questions for shaping and for the `CTFont`
  calls.
- Unicode properties for shaping come from HarfBuzz's own tables (Unicode 17,
  the same as our ICU 78). Bidi, breaking and script itemisation are ICU's.
- Our interface is one call: text (UTF-16, with context before and after),
  range, face instance, size, script, language, direction, features, and a
  buffer that receives glyph ids, advances, offsets, cluster (UTF-16 index) and
  flags (unsafe to break, unsafe to concatenate). The caller owns the buffer.
- Default features, and what the string attributes change
  (`kCTLigatureAttributeName`, `kCTKernAttributeName`, `kCTTrackingAttributeName`,
  `kCTFontFeatureSettingsAttribute`, `kCTCharacterShapeAttributeName`): the
  mapping is `pending-probe` (`coretext/line:line-run` for ligature and kerning
  cases).
- What default-ignorable characters become (deleted, zero-width glyph, which
  glyph id) is `pending-probe` (`coretext/line:line-run`, the ignorable cases).
- A mark with no `GPOS` anchor: fallback positioning or none is `pending-probe`
  (`coretext/line:line-run`, the combining case).

## Layout

### Pipeline

1. **Attributes to style runs.** Cut the attributed string where font, language,
   vertical forms, run delegate, ruby or writing direction change.
2. **Paragraphs.** Cut at paragraph separators (S3, annex 14 hard breaks).
3. **Bidi.** ICU `ubidi` on each paragraph, base level from the paragraph
   style's writing direction, overrides from `kCTWritingDirectionAttributeName`.
4. **Script runs.** ICU script property with the common and inherited rules of
   annex 24; emoji sequences (S3, standard 51) are runs of their own.
5. **Font fallback.** Each run is cut where the font lacks a character; the
   cascade names the font for the rest (see "Cascade").
6. **Shaping.** One call per (font, script, direction, features) run, through
   the shaping cache.
7. **Lines.** Break opportunities from ICU `ubrk` (annex 14); widths from the
   shaped glyphs; a break inside a shaped run reshapes only when the glyph at
   the break is flagged unsafe to break.
8. **Visual order.** Runs are reordered by level for each line (S3, annex 9,
   rules L1 to L4).
9. **Frames.** Lines are stacked in the path's bands.

### Objects

| Object | Holds |
|---|---|
| `CTTypesetter` | The string, paragraphs, bidi levels, script and font runs, shaped glyphs for the whole string, break opportunities. Makes lines for ranges. |
| `CTLine` | An array of runs in visual order, the string range, width, ascent, descent, leading, trailing whitespace width |
| `CTRun` | One font, one direction, one set of attributes: glyphs, positions, advances, string indices, status, text matrix. Storage is shared with the typesetter and not copied |
| `CTFramesetter` | A typesetter and the paragraph styles |
| `CTFrame` | The path, the lines, their origins, the string range and the visible range, the frame attributes |
| `CTRunDelegate` | Callbacks for ascent, descent and width of one glyph |
| `CTParagraphStyle`, `CTTextTab` | Immutable settings |

### Behaviour that documentation leaves open

Every row is `pending-probe`; the design keeps each in one function so that the
measured rule replaces the first guess without touching callers.

| Question | Probe check |
|---|---|
| Line ascent, descent, leading from mixed fonts and sizes | `coretext/line:line` |
| Each option of `CTLineGetBoundsWithOptions`; image bounds | `coretext/line:bounds`, `coretext/line:image-bounds` |
| Offset for a string index inside a ligature; secondary offsets | `coretext/line:offsets`, `coretext/line:carets` |
| String index for a position: the midpoint rule, outside the line | `coretext/line:hits` |
| Where justification puts space; truncation with and without a token | `coretext/line:justified`, `coretext/line:truncated` |
| What `CTTypesetterSuggestLineBreak` returns: trailing spaces, newline kinds, no opportunity, nothing fits | `coretext/typesetter:break`, `coretext/typesetter:wrap` |
| Default tab interval; tab stops and alignments | `coretext/typesetter:whole`, the tab cases |
| Run order and status in bidi lines; embedding and override attributes | `coretext/typesetter:whole-run`, the bidi cases |
| First baseline and line advance in a frame; each paragraph style setting | `coretext/frame:frame-line`, `coretext/frame:style-value` |
| Rounding of `CTFramesetterSuggestFrameSizeWithConstraints` | `coretext/frame:suggest` |
| Non-rectangular paths, fill rule, path width, progression | `coretext/frame:frame-line`, the path and progression cases |
| A run delegate's glyph and metrics | `coretext/frame:attachment-line-run` |
| Vertical forms: matrix, positions, advances | `coretext/frame:vertical-line-run` |

## Fonts: descriptors, matching, registry, cascade

### Descriptors and matching

A `CTFontDescriptor` is a dictionary of attributes. Matching it against the
registry gives a normalised descriptor that names one face. `CTFontCreateWith...`
always returns a font; when nothing matches it returns Helvetica (measured,
`coretext/descriptor:create-with-name`). A PostScript, full or family name all
find a font; size 0 means 12.

Design: the registry holds one record per face with the attributes matching
needs (PostScript name, family, style, display name, symbolic traits, weight,
width, slant, languages, character coverage summary, format, URL, registration
scope). Matching filters by the given attributes, then orders candidates by a
distance over weight, width and slant. The order, the weight scale (how
`usWeightClass` becomes `kCTFontWeightTrait`) and the mandatory-attribute rule
are `pending-probe` (`coretext/descriptor:match-all`, `coretext/font:traits`); the
probe uses a family of nine faces that we build, so the answer is exact.

### Registry and scopes (ADR-940)

- Process scope lives in the library.
- Session and user scopes, and the system's own fonts, are kept by a daemon,
  `fontd`, that scans `/System/Library/Fonts`, `/Library/Fonts` and
  `~/Library/Fonts` (D1 names these as where fonts are installed), validates
  each file with the parser in its own process, and publishes one read-only
  index that every process maps. A process never parses a font to learn that
  it exists.
- `kCTFontManagerRegisteredFontsChangedNotification` comes from the local
  centre; the distributed one delivered nothing for process scope (measured,
  `coretext/manager:notification`).
- Errors are in the domain `com.apple.CoreText.CTFontManagerErrorDomain`
  (measured, `coretext/manager:register`, `:unregister`): 101 for a file that
  is not there, 103 for one that is no font, 105 for a URL registered already,
  201 for unregistering a URL that is not registered.
- **A difference on purpose.** On macOS 26.3 a program that unregisters the same
  font descriptors twice is ended by an exception inside CoreText. Ours reports
  error 201, as both systems do for URLs.
- The probes register in process scope only; user and session scope are not
  measured, because measuring them would change the owner's Mac.

### Cascade (ADR-941)

The cascade is data: a property list we write that maps (script, language) to an
ordered list of families, with one list per generic class (sans, serif,
monospace, rounded, emoji). `CTFontCopyDefaultCascadeListForLanguages` and
fallback in layout read the same table. Han follows the language order
(`ja`, `zh-Hans`, `zh-Hant`, `ko`). The last entry is a last-resort font that
has a glyph for every code point.

Which font macOS picks for each script is `pending-probe`
(`coretext/cascade:for-string`, `coretext/cascade:cascade-list`). We record names only.
Our table then names our font for each of Apple's, by the map below.

## The fonts we ship (ADR-936, ADR-937)

We never ship, download or copy Apple's fonts. One metric of one font is taken
from a Mac: the advance widths of our system font equal those of Apple's system
font, by the user's decision of 2027-01-01 (ADR-936). They are measured with
public calls (R340), never read from a font file. No other metric of an Apple
font goes into a font of ours. ADR-16 already admits fonts under the SIL Open Font
License. The first set, all OFL 1.1 or Apache 2.0, each to be checked at its
pinned release before it is vendored:

| Programs ask for | We give | Why this one |
|---|---|---|
| The system font (`CTFontCreateUIFontForLanguage`, `.AppleSystemUIFont`, SF Pro names) | A build of Inter with the measured widths, under a name of its own (ADR-946) | A variable neo-grotesque made for screens, with optical size and weight axes |
| SF Mono, Menlo, Monaco, Courier | a monospace of our choice among JetBrains Mono, Source Code Pro; Liberation Mono for Courier | |
| New York, Times, Times New Roman, Georgia | a serif among Source Serif, STIX Two Text; Liberation Serif for Times | |
| Helvetica, Helvetica Neue, Arial | Liberation Sans | Its advance widths were made to match Arial's |
| Symbol, Zapf Dingbats, math | STIX Two Math, Noto Sans Symbols | |
| Apple Color Emoji | Noto Color Emoji, the `COLR` version 1 build | |
| PingFang, Hiragino, Apple SD Gothic Neo, Songti | Noto Sans CJK, Noto Serif CJK | |
| Every other script | Noto Sans and Noto Serif families | |
| Last resort | Unicode's Last Resort Font | OFL, one glyph per block |

The exact families are fixed in phase 4 with a measured table (coverage, file
size, which Apple names each answers).

The name map is a property list: a requested PostScript name, family or display
name maps to a face of ours. A font reached through the map answers name
questions (`CTFontCopyPostScriptName`, `CTFontCopyFamilyName`, descriptor name
attributes) with the name that was asked for, so a document written on GRAPHYX
names the font a Mac expects. `CTFontCopyName` on name-table keys that have no
mapped value, `CTFontCopyTable` and the font's URL tell the truth about the
file (ADR-937).

**What differs from macOS, plainly.** Our fonts are different designs. Ascent,
descent, line gap, kerning and ligatures are not Apple's, and neither are the
advance widths of any font but the system font. So:

- Line breaks, line counts and truncation can differ from a Mac for the same
  text. In the system font they differ only where kerning or a character
  outside the measured set does it.
- A label that just fits on a Mac can be cut here, or leave space: seldom in the
  system font, easily in others.
- Pixel output of text never matches a Mac.
- Text set in a font that the document or program brings with it (embedded or
  registered fonts) is not affected: same bytes, same layout. That is what the
  probes and suites compare, and where "results match macOS" applies.
- For the Helvetica, Times and Courier names the widths are close, because the
  Liberation fonts follow the widths of Arial, Times New Roman and Courier New.
  How close to Apple's fonts is not measured, and we will not measure it by
  copying tables.

A user who owns a Mac's fonts may install them; they then win over the map.

## Objects, memory, threads, errors

- Every public object is a CF type registered with the CF runtime: `CFRetain`,
  `CFRelease`, `CFEqual`, `CFHash`, `CFCopyDescription` and `...GetTypeID` work.
  Create and Copy functions follow the CF ownership rule (D1).
- All objects are immutable after creation, except `CTMutableFontCollection`,
  and may be used from any thread at once. That is more than D1 promises: there,
  all functions are thread-safe and font objects can be used from several
  threads at once, but the layout objects should be used in a single one.
- Caches are shared and locked by stripe; no lock is held while calling out (a
  run delegate callback, a CF callback).
- Functions that can fail return `NULL` or `false`, and the font manager gives a
  `CFError` in `kCTFontManagerErrorDomain` with the documented codes. `NULL`
  arguments: what macOS does is not measured; we return the failure value and do
  not crash, except where a probe shows a program-visible difference.
- Allocation failure is reported as failure of the call, never a crash.

## Performance

R339 (`coretext/speed`) timed public calls on the owner's Mac (arm64, macOS
26.3) with the test font; the fastest of five rounds:

| Row | Apple's |
|---|---|
| `open-face`, from data to a `CTFont` | 10 005 ns |
| `cmap-bmp` | 4.4 ns a character |
| `advances` | 1.7 ns a glyph |
| `outline-glyf` | 126 ns a glyph |
| `line-latin-cold`, 71 characters, once | 77.6 us a character |
| `line-latin-warm` | 73.5 ns a character |
| `frame-book`, 73 174 characters | 51 ns a character |
| `typesetter-breaks` | 41 ns a character |

These are the numbers to reach on the same machine. Ours are not measured
there, so nothing is claimed yet; the floors in CI are our own first
measurements.

Design:

1. **No allocation per glyph.** A typesetter owns one arena; glyph ids,
   advances, positions and string indices are parallel arrays sized once per
   paragraph. A `CTRun` is a window into them. `CTRunGetGlyphsPtr`,
   `CTRunGetPositionsPtr`, `CTRunGetAdvancesPtr` and `CTRunGetStringIndicesPtr`
   return pointers into the arrays.
2. **Character to glyph.** Per face, a two-level table built lazily for the
   Basic Multilingual Plane pages that are used, and the `cmap` format 12 binary
   search otherwise. `CTFontGetGlyphsForCharacters` does no allocation.
3. **Advances.** Read from `hmtx` bytes in place; variable instances cache the
   delta per glyph in a flat array made on first use.
4. **Shaping cache.** Keyed by face identity, size class (shaping is in font
   units, so size is not in the key unless `trak` or optical size applies),
   script, language, direction, features and the text of the word; bounded in
   bytes; entries are evicted by clock. Words shorter than 32 UTF-16 units
   only. A hit copies glyphs into the arena.
5. **Shape plans** are cached per (face, script, language, direction, features).
6. **Fallback cache.** (base font, character block, language) to font.
7. **Registry.** One mapped index; name lookups are a hash probe.
8. **Rasterised glyphs** are CoreGraphics' cache; CoreText hands over glyph
   runs, never one call per glyph.
9. **Outlines** are decoded on demand into the caller's sink; no intermediate
   path object in the parser.

Benchmarks (`Tests/host/coretext_bench`, rows in the bench gates of
`Tools/ci/bench-floor.sh`), each with a stored floor once measured:

| Row | Measures |
|---|---|
| `open-face` | Opening a face from mapped bytes, ns |
| `cmap-bmp`, `cmap-astral` | `CTFontGetGlyphsForCharacters`, ns a character |
| `advances` | `CTFontGetAdvancesForGlyphs`, ns a glyph |
| `outline-glyf`, `outline-cff`, `outline-gvar` | ns a glyph |
| `shape-latin`, `shape-arabic`, `shape-devanagari` | ns a glyph against HarfBuzz called directly (our overhead must stay under 10 %) |
| `line-latin-cold`, `line-latin-warm` | `CTLineCreateWithAttributedString` for an 80-character line, ns |
| `frame-book` | A framesetter over 88 723 characters into 400-point columns, ms, and allocations counted (must not grow with glyph count) |
| `match-name`, `match-traits` | Descriptor matching against a registry of 1000 faces, ns |

## Tests

- **Host suites** (`Tests/host/fontparser_*`, `Tests/host/coretext_*`): expected
  values come from the test font's definition (its advances and coordinates are
  written in `testfont.h`), from the standards, and from probe results once a
  Mac has answered. Never from our own output (as the libcc_kext rule in
  `.mlai/CONVENTIONS.md`).
- **Fuzzers** as in "Rules for untrusted bytes".
- **Shaping**: HarfBuzz's own shaping tests for the vendored tag run through our
  interface; the Unicode text rendering tests if their licence is accepted then.
- **Boot test of the parser**: `/bin/fontservices` of the userland image links
  `FontServices`, maps the test font from a file, and folds every answer for the
  host suite's sample fonts into the number that the host suite expects.
- **Boot test**: a program in the userland image that links `CoreText`, opens
  the test font from bytes, and prints metrics, glyphs, advances and one
  outline; the boot script compares the lines with the host suite's.
- **Conformance** (`Tests/conformance/CoreText`): the probes themselves, built
  against our headers and run on GRAPHYX, compared line by line with the Mac's
  results file, with a list of accepted differences that must be empty for
  test-font lines.
- **Exports**: `Tools/ci/exports.sh` holds the built framework to
  `Docs/spec/CoreText-exports.md`.

## Phases

One pull request per phase, each merged before the next starts.

| Phase | Pull request contains |
|---|---|
| 0 | This document, ADR-930 to ADR-946, the census, the probes and requests R330 to R339. No framework code |
| 1 | FontParser alone, because `CGFont` waits for it: containers, the phase 1 tables, everything `CGFont` needs (rule 3 above), outlines for `glyf`, `CFF `, `CFF2`, variation instancing, the limits table, fuzz targets in CI, host suites with exact values on both architectures, a boot test that opens the test font in the userland image |
| 1b | CoreText headers for every type (ADR-310 rule). `CTFont` and `CTFontDescriptor` basics over a face from data or URL: metrics, names, traits, glyph lookup, advances, bounding boxes, tables, `CTFontCreatePathForGlyph`, `CTFontCopyGraphicsFont`, `CTFontCreateWithGraphicsFont`; `CTFontManagerCreateFontDescriptor(s)FromData`. Host suites, the boot test through `CTFont` |
| 2 | HarfBuzz vendored (VENDORS, provenance, licence gates). The shaping interface and cache. Itemisation: bidi, scripts. `CTLine` and `CTRun` from a typesetter for one line, without fallback. HarfBuzz's tests through our entry. Shaping benchmarks |
| 3 | `CTTypesetter` breaking, tabs, `CTParagraphStyle`, `CTTextTab`, `CTFramesetter`, `CTFrame`, truncation, justification, run delegates, vertical text, ruby |
| 4 | The registry and `fontd`, scopes and notifications, descriptor matching, `CTFontCollection`, the cascade and fallback in layout, the shipped fonts (vendored, with licences), the name map |
| 5 | Drawing: `CTFontDrawGlyphs`, `CTLineDraw`, `CTRunDraw`, `CTFrameDraw`, decorations, colour glyphs (`COLR`, `CPAL`, `sbix`), once CoreGraphics' context is merged |

After each Mac run of the probes, the measured rules replace the `pending-probe`
marks here and the suites gain the Mac's values.

## Open points

1. The coordinator accepted
   `PrivateFrameworks/FontServices` as the parser's home on 2027-01-01; the
   directory is declared in `Tools/ci/layout.txt` and DESIGN 3.2 by the pull
   request that creates it (phase 1). Phase 1 holds nothing that waits for
   CoreGraphics.
2. The Objective-C class of a `CTFont` in a program that has loaded AppKit.
3. Everything marked `pending-probe` above: the answers are in the results file
   and become rules with their phase. R340 (`coretext/widths`) has not run.
4. Whether macOS 26.5 still reads Type 1, bitmap and `.dfont` fonts: not
   measured; a later request if a program in the census needs them.
5. Synthetic bold: not measured.
6. Downloadable fonts (`kCTFontDownloadableAttribute`,
   `CTFontDescriptorMatchFontDescriptorsWithProgressHandler`): Keynote imports
   the keys (C1). There is no Apple asset server for us; the call will report
   that nothing is downloadable. How Keynote reacts is not tested.
7. `kCTAdaptiveImageProviderAttributeName` (C1) is a recent addition; its
   behaviour is not specified here yet.
8. Our speed for the benchmark rows on the machine that gave Apple's: not
   measured.
