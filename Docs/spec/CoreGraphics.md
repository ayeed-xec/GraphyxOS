<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreGraphics 26.5

The parity target is macOS 26.5's `CoreGraphics.framework` on x86_64 and arm64: the library
that programs link as
`/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics`, with the same
public names, binary interface, object behavior and drawing results.

This document says what macOS does and where each statement comes from. How GRAPHYX builds
it is in [../design/COREGRAPHICS.md](../design/COREGRAPHICS.md); why, in ADR-890 to ADR-908.
The names are listed in [CoreGraphics-exports.md](CoreGraphics-exports.md).

Every probe of the `coregraphics` group but `clip` has run on a Mac with macOS 26.3 (M2), and the
claims marked M2 are of 26.3, not of the target, 26.5. `clip` did not compile there. What no line
answers is marked `pending-probe`, with the reason; the last section lists it. Where a claim gives
a rule, the rule is ours: it agrees with the cited lines, and the claim names the lines that it
does not reach. Where GRAPHYX does something else on purpose the claim says "Deliberate
difference".

## Sources

Allowed sources are Apple's public documentation, public standards, the names that
programs import, and probe runs on a Mac. Nothing here comes from Apple's compiled code, from
Apple source that is not published under an open licence, or from the old desktop tree
(ADR-161).

| Id | Source |
|---|---|
| D1 | Apple Developer Documentation, Core Graphics: `https://developer.apple.com/documentation/coregraphics` and the pages of each type and function below it |
| D2 | Quartz 2D Programming Guide: `https://developer.apple.com/library/archive/documentation/GraphicsImaging/Conceptual/drawingwithquartz2d/Introduction/Introduction.html` |
| D3 | Apple Developer Documentation, Core Foundation, `CGPoint`, `CGSize`, `CGRect`, `CGFloat`, `CGAffineTransform`: `https://developer.apple.com/documentation/corefoundation` |
| D4 | Threading Programming Guide, "Thread Safety Summary": `https://developer.apple.com/library/archive/documentation/Cocoa/Conceptual/Multithreading/ThreadSafetySummary/ThreadSafetySummary.html` |
| D5 | Apple Developer Documentation, ImageIO: `https://developer.apple.com/documentation/imageio` |
| S1 | ISO 32000-1:2008, Document management: Portable document format, PDF 1.7 (graphics model, paths, stroking, blend modes, shadings, functions, colour spaces, file structure) |
| S2 | ICC.1:2010 (profile version 4.3), and ICC.1:2001-04 (version 2.4), International Color Consortium |
| S3 | IEC 61966-2-1:1999 with Amendment 1:2003, sRGB |
| S4 | SMPTE EG 432-1:2010 and RP 431-2:2011, the P3 primaries and white points |
| S5 | ITU-R BT.709-6, BT.2020-2 and BT.2100-2 |
| S6 | W3C Compositing and Blending Level 1 (the same formulas as S1 11.3.5) and T. Porter, T. Duff, "Compositing Digital Images", SIGGRAPH 1984 |
| S7 | ISO/IEC 14496-22 (OpenType), Apple's TrueType Reference Manual, Adobe Technical Notes 5176 and 5177 (CFF, Type 2 charstrings) |
| S8 | ISO/IEC 15948 (PNG), ITU-T T.81 (JPEG), RFC 1950 and 1951 |
| S9 | Adobe RGB (1998) Color Image Encoding, ISO 22028-2 (ROMM RGB), CIE 15:2004 (Lab, XYZ, Bradford adaptation as in S2 Annex E) |
| I1 | `Docs/spec/census/com-apple-iwork-keynote-demand.md`: the 343 names Keynote 14.4 imports from CoreGraphics (the file lists the first 200) |
| I2 | `Docs/spec/census/com-google-geminimacos-demand.md`: the 322 names the Gemini app imports, 38 of them Swift |
| I3 | `Docs/spec/census/firefox-seed.md`: what Firefox calls |
| M1 | `Tests/probes/results/20261229T174502Z-Mac16,12-25G83-disk.txt`: what the libraries on a Mac with macOS 26.5 say of themselves |
| M2 | `Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt`: the probes R300 to R312 and R318 (`Tests/probes/REQUESTS.md`) on a Mac15,6 (Apple M3 Pro) with macOS 26.3 (25D125), built with the SDK 26.5 (25F70). Cited with probe and check. Its x86_64 lines ran under Rosetta on the same Mac |
| M3 | `Tests/probes/results/20270102T054741Z-Mac16,12-25G83-disk.txt`: R309, R313, R319 and R329 on a Mac16,12 (Apple M4) with macOS 26.6.2 (25G83), both architectures |

## What Apple ships

1. The library's install name is the path above and its framework version is `A`. (D1) Its
   current version is 1965.6.3 and its compatibility version 64.0.0. (M1)
2. CoreGraphics holds two things under one name. The first is Quartz 2D: geometry, colour,
   paths, images, contexts, PDF and fonts. The second is "Quartz Display Services" and "Quartz
   Event Services": displays, windows and events, which talk to the window server. (D1)
3. The functions of the second part are SkyLight's. CoreGraphics passes them on name by name:
   `_CGMainDisplayID` of CoreGraphics is a re-export of SkyLight's `_SLMainDisplayID`. 191 of the
   public names are such re-exports, each renamed from `CG` to `SL`, and with the names that no
   public header declares there are 1244. The constants, such as the keys of `CGSession.h` and
   `CGWindow.h`, are data of CoreGraphics itself. (M2, `coregraphics/library:owner`, `export`,
   `export-total`) Our window server's client half is SkyLight too (ADR-400).
4. CoreGraphics re-exports no whole library. It links 26: SkyLight upward, and among the others
   CoreFoundation, Foundation, libobjc, libSystem, Accelerate, IOSurface, CFNetwork, Security,
   CoreServices, libicucore, libxml2, libz, libc++, `FontServices.framework/libFontParser.dylib`
   and seven of Swift's libraries. (M1; the same 26 in M2, `coregraphics/library:link`)
5. `CGImageSource` and `CGImageDestination` are ImageIO's, a framework of its own (D5).
   CoreGraphics itself has only `CGImageCreateWithPNGDataProvider` and
   `CGImageCreateWithJPEGDataProvider` for files (D1). Both functions are in CoreGraphics (M2,
   `coregraphics/library:owner`), and ImageIO is not among the libraries it links (claim 4).
   Which code decodes for them is pending-probe: the lines name the library of the function and
   not what it calls.
6. Programs written in Swift import names of the module `CoreGraphics` from this library (I2:
   38 names such as the `CGPath` and `CGContext` extensions). They are the Swift overlay: 963
   names on 26.3 (M2, `coregraphics/library:swift-count`).
7. `CGFloat`, `CGPoint`, `CGSize` and `CGRect` are defined in `CoreFoundation/CFCGTypes.h`
   (D3, ADR-328). The SDK has that file, and a search finds `CGFloat` and `CGRectEdge` in it, each
   a second time in `CGBase.h` and `CGGeometry.h`. (M2, `coregraphics/library:type-home`) Whether
   `CGVector`, `CGAffineTransform` and `CGAffineTransformComponents` are there too is
   pending-probe: the search takes only `struct` followed at once by the name and misses one with
   a macro between, so that it does not even find `CGPoint` there.

## Headers

The public headers, by what they hold and by the phase that implements them (the phases are
in the design). PR 1 installs every header of phases 1 to 9 with its types and
declarations; a function is exported only from the phase that implements it (ADR-900).

| Header | Holds | Phase |
|---|---|---|
| `CGBase.h`, `CGError.h` | macros, `CGFLOAT_*`, `CGError` | 1 |
| `CGGeometry.h`, `CGAffineTransform.h` | points, sizes, vectors, rectangles, transforms | 1 |
| `CGColorSpace.h`, `CGColor.h` | colour spaces and colours | 1 (sRGB, Display P3, grey, device and their linear and extended forms), 6 (ICC, Lab, indexed, CMYK, the rest) |
| `CGColorConversionInfo.h`, `CGConvertColorDataWithFormat.h` | conversions as objects, buffers | 6 |
| `CGPath.h` | paths | 1; the set operations of macOS 13 in 10 |
| `CGDataProvider.h`, `CGDataConsumer.h` | byte sources and sinks | 1 |
| `CGImage.h` | images in memory | 1 (the object), 5 (drawing), 6 (PNG and JPEG providers) |
| `CGContext.h` | the drawing context | 1 (state, paths, fills, strokes, clips), then one part in each of 2 to 7 |
| `CGRenderingBufferProvider.h` | providers of buffers to draw into (6 functions; M2) | none yet |
| `CGBitmapContext.h` | contexts that draw into memory | 1 (8-bit grey, grey with alpha, alpha and RGB), 5 (16-bit and float) |
| `CGGradient.h`, `CGShading.h`, `CGFunction.h` | gradients | 2 |
| `CGPattern.h` | patterns | 3 |
| `CGLayer.h` | layers | 4 |
| `CGFont.h` | font files, glyph drawing | 7 |
| `CGPDFDocument.h`, `CGPDFPage.h`, `CGPDFObject.h`, `CGPDFArray.h`, `CGPDFDictionary.h`, `CGPDFStream.h`, `CGPDFString.h`, `CGPDFScanner.h`, `CGPDFContentStream.h`, `CGPDFOperatorTable.h` | reading PDF | 8 |
| `CGPDFContext.h`, `CGPSConverter.h` | writing PDF, converting PostScript | 8 |
| `CGToneMapping.h`, `CGITUToneMapping.h`, `CGEXRToneMappingGamma.h` | tone mapping for HDR | 6 |
| `CGDirectDisplay.h`, `CGDisplayConfiguration.h`, `CGDirectPalette.h`, `CGDisplayFade.h`, `CGDisplayStream.h`, `CGDirectDisplayMetal.h` | displays | 11 |
| `CGWindow.h`, `CGWindowLevel.h`, `CGSession.h` | windows, levels, the session | 11 |
| `CGEvent.h`, `CGEventSource.h`, `CGEventTypes.h`, `CGRemoteOperation.h` | events | 11 |
| `CoreGraphics.h` | includes the others | 1 |

The numbers of enumerators are those of `coregraphics/types:enum`
(`20270101T193152Z-Mac15,6-25D125-disk.txt`: SDK 26.5 on macOS 26.3, both architectures). Two were
not asked and are not measured: `kCGEncodingFontSpecific` and `kCGEncodingMacRoman`. Apple's
current pages name enumerators and mostly do not print their values, so one that is neither printed
nor measured is left out of the headers, and so are the layouts of `CGContentToneMappingInfo` and
`CGBitmapParameters`.

The 26.5 SDK has 50 headers (M2, `coregraphics/library:sdk` and `header`): those of the table.
862 names that they declare are exported, 537 functions, 134 constants and the 191 of claim 3 (M2,
`coregraphics/library:export-total`, `export-count`). `CGSetLocalEventsFilterDuringSupressionState`,
spelt so, is the only one of them that the SDK's stub lacks (`not-in-stub`).

The compiler's nullability checks, as the build of the probes with `-Werror` showed them: the
rectangles of `CGContextClipToRects` must not be `NULL`. `NULL` is taken for the release function
of `CGDataProviderCreateWithData`, the space of `CGColorCreate`,
`CGColorCreateCopyByMatchingToColorSpace` and `CGImageCreateCopyWithColorSpace`, the mask of
`CGContextClipToMask`, the provider of `CGImageCreate` and the path of `CGContextAddPath`. The
`bitmapInfo` of `CGBitmapContextCreate` and `CGBitmapContextCreateWithData` is a `uint32_t`.

## Types and binary interface

8. `CGFloat` is `double` on both targets; `CGFLOAT_IS_DOUBLE` is 1. (D3)
9. Layouts, in bytes: `CGPoint {x, y}` 16; `CGSize {width, height}` 16; `CGVector {dx, dy}`
   16; `CGRect {origin, size}` 32; `CGAffineTransform {a, b, c, d, tx, ty}` 48;
   `CGAffineTransformComponents {scale: CGSize, horizontalShear, rotation, translation:
   CGVector}` 48. All fields are `CGFloat`, alignment 8. (D1, D3; M2,
   `coregraphics/types:layout`)
10. The compiler derives how they are passed from those definitions: on arm64 a `CGPoint`,
    `CGSize`, `CGVector` and `CGRect` travel in two and four floating-point registers and a
    `CGAffineTransform` by reference; on x86_64 a `CGPoint` travels in two SSE registers and a
    `CGRect` and a `CGAffineTransform` in memory. Nothing of ours decides this; the layouts
    must be exact, and the struct names too, because the name is in the Objective-C type
    encoding (ADR-328).
11. `CGRectZero`, `CGPointZero`, `CGSizeZero`, `CGRectNull`, `CGRectInfinite` and
    `CGAffineTransformIdentity` are exported constants, not macros. (D1) `CGRectNull` is
    `{inf, inf, 0, 0}`. `CGRectInfinite` has both origins at -`DBL_MAX`/2 and both sizes
    `DBL_MAX`. (M2, `coregraphics/types:constant`)
12. Every enumerator's value is part of the interface. The header values come from D1 and are
    those of `coregraphics/types:enum` (M2); a value that neither states stays out of the
    header (ADR-310).
13. These are Core Foundation types with a public `GetTypeID` function: `CGColor`,
    `CGColorSpace`, `CGPath`, `CGImage`, `CGContext`, `CGDataProvider`, `CGDataConsumer`,
    `CGFont`, `CGGradient`, `CGShading`, `CGFunction`, `CGPattern`, `CGLayer`,
    `CGPDFDocument`, `CGPDFPage`, `CGColorConversionInfo`, `CGDisplayMode`, `CGEvent`,
    `CGEventSource`, `CGPSConverter`, `CGDisplayStream`. (D1) `CFRetain`, `CFRelease`,
    `CFEqual`, `CFHash` and `CFCopyDescription` work on them. By M2:
    - `CFCopyTypeIDDescription` gives the type's name, and the type ids differ from each other
      (`coregraphics/types:type-id`; `CGDisplayStream` was not asked).
    - `CFCopyDescription` starts with the type and the address, as in
      `<CGDataProvider 0x... [0x...]>`; colours, spaces, images and contexts add what they hold.
      A path is `Path 0x...:` and a line for each element (`description`).
    - `CFEqual` of colours compares the space and the components. An sRGB colour and a device
      RGB one are not equal. Paths are equal by their elements; `CFHash` of two paths that
      differ may be the same. An image equals only itself, not a copy of it (`equal-hash`).
    - `CGColorCreateCopy` returns the same object, `CGPathCreateCopy` always a new one. A named
      space and a device space is one shared object that is never freed: its retain count is
      4294967295 (`equal-hash`, `retain`).
    - An image retains its provider. A context retains a colour once for the fill, once for the
      stroke and again in each saved state (`retain`).
14. `CGPDFObjectRef`, `CGPDFDictionaryRef`, `CGPDFArrayRef`, `CGPDFStreamRef` and
    `CGPDFStringRef` are not Core Foundation types: the document owns them and they have no
    retain or release function. `CGPDFScanner`, `CGPDFContentStream` and `CGPDFOperatorTable`
    have their own retain and release functions and no `GetTypeID`. (D1)
15. Each type's `Retain` and `Release` function takes `NULL` and does nothing. (D1: "does not
    cause an error if the parameter is NULL") So do the getters that were asked: a number is 0,
    a pointer `NULL`, `CGPathIsEmpty` true and `CGPathGetBoundingBox` the null rectangle. Two
    `NULL` colours are equal, and two `NULL` paths. (M2, `coregraphics/types:null`)
16. An immutable object may be used from several threads at once; a context and a mutable
    path belong to one thread at a time. (D4)

## Geometry

17. A rectangle may have a negative width or height; it then describes the same region as its
    standard form, and every function takes the standard form first. `CGRectStandardize`
    returns it. (D1)
18. `CGRectGetMinX`, `MidX`, `MaxX`, `MinY`, `MidY`, `MaxY`, `Width` and `Height` answer for
    the standard form. (D1)
19. `CGRectIsNull` is true for `CGRectNull`, and `CGRectIsEmpty` for a null rectangle and for one
    whose width or height is 0. (D1) On 26.3 a null rectangle is one whose origin is infinite,
    whatever its size: `{inf, inf, 10, 10}` is null and empty. An origin of -infinity is neither.
    (M2, `coregraphics/geometry:rect-is`)
20. `CGRectIntersection` returns `CGRectNull` when the two do not intersect; `CGRectUnion`
    returns the other rectangle when one is null. (D1) That one comes back as it was given,
    negative sizes too. Rectangles that only touch have an intersection without width or height,
    which is not null, and yet `CGRectIntersectsRect` is false for them. (M2,
    `coregraphics/geometry:rect-union`, `rect-intersection`, `rect-intersects`)
21. `CGRectContainsPoint` counts the minimum X and minimum Y edges as inside and the maximum
    edges as outside. (D1)
22. `CGRectIntegral` returns the smallest rectangle with integer origin and size that
    contains the source. (D1)
23. `CGRectInset` returns `CGRectNull` when the insets would leave a negative width or
    height; a null rectangle stays null under `CGRectInset` and `CGRectOffset`. (D1)
24. `CGRectDivide` cuts `amount` from the named edge into `slice` and leaves the rest in
    `remainder`. (D1)
25. The dictionary forms have the keys `X`, `Y`, `Width`, `Height`. (D1) Their values are
    64-bit floating-point numbers; the readers take integers and 32-bit ones too. With a key
    missing a reader returns false and has stored the values that it read before it. (M2,
    `coregraphics/geometry:dictionary`) Values that are strings end the program on macOS 26.3
    with an Objective-C exception (the same check, cases `point-strings`, `size-strings`,
    `rect-strings`).
    Deliberate difference: ours returns false and leaves the output as it was.
26. Not stated by D1, and measured (M2, `coregraphics/geometry`):
    - A rectangle without width or height still lies somewhere: it intersects and is contained
      in a rectangle around it (`rect-intersects`, `rect-contains-rect`). It contains no point
      (`rect-contains-point`). A null rectangle is contained in every rectangle and intersects
      none.
    - `CGRectEqualToRect` compares the standard forms (`rect-equal`). NaN equals nothing, and
      -0 equals 0 (`point-equal`, `size-equal`).
    - `CGRectDivide`: a negative amount cuts nothing. One beyond the rectangle, infinite too,
      gives the whole as the slice; the remainder then lies at the far edge with size 0. A NaN
      amount gives NaN in both (`rect-divide`).
    - A NaN origin or size stays one in the getters, and no comparison with it parts two
      rectangles: `{nan, 20, 30, 40}` intersects `{10, 20, 30, 40}` (`rect-get`,
      `rect-intersects`). No rectangle contains a point with NaN (`rect-contains-point`).
    - `CGRectIntegral` leaves the null rectangle and `CGRectInfinite` as they are; an origin of
      -infinity gives a NaN size (`rect-integral`). `CGRectInfinite` moved or inset by 1 or 2 is
      itself, which is the rounding of doubles (`rect-offset`, `rect-inset`).

### Affine transforms

27. A transform maps `x' = a x + c y + tx`, `y' = b x + d y + ty`. (D1)
28. `CGAffineTransformConcat(t1, t2)` is the matrix product `t1 * t2`: `t1` is applied to a
    point first. `CGAffineTransformTranslate`, `Scale` and `Rotate` multiply the new matrix in
    front of `t`, so the new operation is applied to a point first. (D1)
29. `CGAffineTransformMakeRotation(angle)` is `{cos, sin, -sin, cos, 0, 0}`. (D1) The entries
    are those of `cos` and `sin` of the C library, so a quarter turn has 6.123233995736766e-17
    where the exact matrix has 0. (M2, `coregraphics/geometry:transform-make`)
30. `CGAffineTransformInvert` returns its argument unchanged when the matrix cannot be
    inverted. (D1) That is a determinant of exactly 0, also one that underflows to 0. One of
    1e-300 is inverted, and one of 1e-320 gives infinite and NaN entries. (M2,
    `coregraphics/geometry:transform-invert`)
31. `CGRectApplyAffineTransform` returns the smallest rectangle that contains the four
    transformed corners. (D1) The null rectangle and `CGRectInfinite` come back as they are,
    whatever the matrix. (M2, `coregraphics/geometry:transform-apply`)
32. `CGAffineTransformDecompose` and `CGAffineTransformMakeWithComponents` exist from macOS
    13. (D1) The parts are applied to a point in the order scale, shear, rotation, translation:
    `a = sx cos`, `b = sx sin`, `c = sy (shear cos - sin)`, `d = sy (shear sin + cos)`. The
    height is never negative: `{2, 0, 0, -3, 0, 0}` is a scale of -2 by 3 and a rotation by half
    a turn. (M2, `coregraphics/geometry:transform-decompose`)

On arm64 the last digit of a product and sum is that of one rounding, on x86_64 that of two, so
some results differ between the two in the last digit (M2, `coregraphics/geometry`, both parts).

## Paths

33. A path is a list of elements of five types: move to point (1 point), add line (1), add
    quadratic curve (2), add cubic curve (3), close subpath (0). `CGPathApply` passes them in
    order. (D1)
34. Every builder takes an optional transform that is applied to the points as they are
    added. (D1)
35. `CGPathGetBoundingBox` is the box of all points including control points;
    `CGPathGetPathBoundingBox` is the box of the curve itself. Both are `CGRectNull` for an
    empty path. (D1)
36. `CGPathAddArc`'s `clockwise` flag is meant for a flipped coordinate system: in the default
    system, with y up, `clockwise == true` draws the arc that runs clockwise. If the path has
    a current point, a line joins it to the arc's start. (D1)
37. `CGPathAddRoundedRect` requires a corner width of at most half the rectangle's width and a
    corner height of at most half its height. (D1) On 26.3 a larger one is cut to that half, and
    with one of the two 0 or negative the result is the plain rectangle. (M2,
    `coregraphics/path:build`)
38. `CGPathContainsPoint` uses the even-odd rule when `eoFill` is true and the winding rule
    otherwise, and treats an open subpath as closed. (D1)
39. `CGPathCreateCopyByDashingPath` and `CGPathCreateCopyByStrokingPath` return new paths;
    the stroked one is such that filling it draws what stroking the original would. (D1)
40. `CGPathCreateCopyByFlattening` and the nine set functions (`ByNormalizing`,
    `ByUnioningPath`, `ByIntersectingPath`, `BySubtractingPath`,
    `BySymmetricDifferenceOfPath`, `OfLineBySubtractingPath`, `OfLineByIntersectingPath`,
    `CGPathCreateSeparateComponents`, `CGPathIntersectsPath`) exist from macOS 13. (D1)
41. Not stated by D1, and measured (M2, `coregraphics/path`):
    - **Elements in order** (`build`). A move right after a move replaces it. A line or curve
      without a current point adds nothing, and so does closing an empty path or closing twice.
      After a close the current point is the subpath's start; a line that follows goes on from
      there, and no move is put in.
    - **Shapes** (`build`). A rectangle starts at its minimum corner, goes to maximum x, then to
      maximum y, and is closed; negative sizes are made positive first. An ellipse is four cubics
      from the middle of its maximum x side towards maximum y, with control points at
      0.5522847498 of the radius. A rounded rectangle starts in the middle of its maximum x side
      and goes the same way.
    - **Arcs** (`arc`). A cubic for each quarter turn and one for the rest, whose control distance
      is 4/3 tan(sweep/4) of the radius. Counterclockwise, whole turns are added to the end angle
      until it is not below the start; clockwise they are added to the start. So 0 to 4 pi is two
      turns one way, and nothing but the first point the other way. A sweep of 1e-9 makes no curve.
      `CGPathAddRelativeArc` goes by the sign of its angle. Deliberate difference: ours makes at
      most 1024 turns in one arc.
    - **`CGPathIsRect`** (`is-rect`). True for a path that was added as one rectangle, also
      without width or height or turned by a quarter, and for a move, three lines and a close
      along the axes from any corner in either direction, with a fourth line back to the start or
      without. Not without the close, not with one more point, and not when a move came before
      `CGPathAddRect` or after it.
    - **`CGPathContainsPoint`** (`contains`). A point exactly on an edge, a corner or the curve is
      inside, by both rules; one 1e-12 outside is not. A path of one point contains that point. A
      point with NaN is outside.
    - **`CGPathEqualToPath`** (`equal`). The same elements with the same numbers; -0 equals 0, and
      one step of the last digit is a difference. Four lines and a close do not equal the same
      rectangle from `CGPathAddRect`. Every copy is a new object, and later changes of the
      original do not reach it (`copy`).
    - **Not numbers** (`nan`). A move, or a line whose end is not finite, is not added. Control
      points may be anything. A rectangle and an ellipse are added with what they have.
    - **Flattened copies** (`flatten`). A curve is cut at equal steps of its parameter into a
      power of two of lines: the least for which 3/4 of its longest second difference of control
      points, over the square of the count, is within the threshold (Wang's bound). The sign of
      the threshold does not count; NaN gives one line. A threshold of 0 gives 2^17 lines on
      macOS. Deliberate difference: ours makes at most 1024 of a curve.
    - **Dashed copies** (`dash`). Each dash is an open subpath, goes through corners, and keeps
      curves as curves. The pattern starts again with each subpath. On a closed one the first
      dash starts at its start and the last ends there; the two are not joined. An odd number of
      lengths is used twice over. A negative length counts as positive, a dash of length 0 is
      2^-16 long, a negative phase is taken. No lengths, or NaN among them or as the phase: the
      path comes back as it was. When all are 0 the copy has no elements. The places of dashes on
      a curve are those of its length along lines; the last dash of `cubic-1-1` ends up to 0.19
      away in ours. Deliberate difference: ours makes at most 1,000,000 dashes of a subpath and
      leaves the rest solid; macOS made all of 10,000,000. A stroke whose dash and gap are
      each 1/200 pixel or less is a solid line on macOS, caps included, and takes no longer than one;
      ours does so for patterns of at most 1/100 pixel. Where between that and a dash of one pixel macOS
      changes is not measured (`coregraphics/dashes:stroke`, M3).
    - **Stroked copies** (`stroke`). An open subpath gives one closed outline, its left side
      forwards and its right side backwards; a closed one gives two. Joins and caps are claim 65.
      Each side of a curve is a cubic. The sign of the width does not count; a width of 0 gives an
      outline without an area.

Lists made of lines agree with macOS element for element. Stroked and dashed copies of curves are
matched by geometry: the cuts that macOS makes in them are not all known.

## Colour

42. A colour space has a model (`CGColorSpaceModel`), a number of components and, for most, a
    name. A colour is a colour space, that many components and an alpha. (D1)
43. `CGColorSpaceCreateWithName` takes the constants of `CGColorSpace.h`. The colour spaces of
    phase 1 and the public definition of each:

    | Name constant | Definition |
    |---|---|
    | `kCGColorSpaceSRGB` | S3: primaries and D65 white of BT.709, the sRGB transfer function |
    | `kCGColorSpaceLinearSRGB` | the same primaries, linear |
    | `kCGColorSpaceExtendedSRGB`, `kCGColorSpaceExtendedLinearSRGB` | the same, with values outside 0 to 1 kept; the transfer function is mirrored for negative values (D1) |
    | `kCGColorSpaceDisplayP3` | S4 primaries, D65 white, the sRGB transfer function (D1) |
    | `kCGColorSpaceLinearDisplayP3`, `kCGColorSpaceExtendedDisplayP3`, `kCGColorSpaceExtendedLinearDisplayP3` | as for sRGB |
    | `kCGColorSpaceGenericGrayGamma2_2` | grey, D65 white, "gamma 2.2" (D1); what it converts by is the sRGB transfer function, linear at the dark end (M2, `coregraphics/color:ramp`) |
    | `kCGColorSpaceLinearGray`, `kCGColorSpaceExtendedGray`, `kCGColorSpaceExtendedLinearGray` | grey, linear and extended forms (D1) |

44. `CGColorSpaceCreateDeviceRGB`, `DeviceGray` and `DeviceCMYK` return device colour spaces.
    (D1) Their names are `kCGColorSpaceDeviceRGB`, `kCGColorSpaceDeviceGray` and
    `kCGColorSpaceDeviceCMYK` (M2, `coregraphics/color:space`). Converted, device RGB has the
    values of sRGB and device grey those of `kCGColorSpaceGenericGrayGamma2_2` (`match`). Device
    CMYK is pending-probe: the probe ended with a signal in all three CMYK cases of `match`, and
    only the bytes of a few CMYK fills were seen (`coregraphics/gstate:colors`).
45. `CGColorCreateCopyByMatchingToColorSpace` converts a colour to another space with a
    rendering intent. (D1) The values follow from S2, S3, S4 and S9, in single precision (M2,
    `coregraphics/color:match`, `ramp`): sRGB 0.5 is 0.21404114365577698 in linear sRGB and 0.5 in
    the grey of claim 43. All four intents give the same between sRGB and Display P3. Values
    outside the target are cut to 0 to 1, unless it is extended. Ours computes in double precision
    from the published numbers; its values are within 1e-6 of the measured ones.
46. A colour's components are cut to 0 to 1 when it is made, unless the space is extended; the
    alpha always is. NaN stays. `CGColorCreateCopyWithAlpha` does not cut: an alpha of 2 is kept.
    A conversion to the colour's own space returns the same object. (M2,
    `coregraphics/color:color`, `intent`)
47. `CGColorGetConstantColor` knows `kCGColorBlack`, `kCGColorWhite` and `kCGColorClear`.
    (D1) They are in `kCGColorSpaceGenericGrayGamma2_2`, and the same object comes back each
    time. (M2, `coregraphics/color:color`)
48. `CGColorSpaceCopyICCData` returns a profile for a space that has one. (D1) GRAPHYX ships
    no Apple profile: the bytes it returns are a profile that GRAPHYX writes from the
    definitions above (ADR-898). On 26.3 every named space has data, and the device, pattern and
    indexed spaces have none. (M2, `coregraphics/color:space-icc`, which prints only the length)
49. An 8-bit context stores `round(255 v)` of each component, after conversion to its space and
    multiplication by the alpha. (M2, `coregraphics/color:draw8`) The flags of the spaces of phase
    1 (M2, `coregraphics/color:space-flags`):
    - `CGColorSpaceIsWideGamutRGB`: the Display P3 spaces, and the extended sRGB ones as well;
    - `CGColorSpaceUsesExtendedRange`: those named extended;
    - `CGColorSpaceSupportsOutput`: all; only pattern and indexed spaces do not;
    - `IsPQBased`, `IsHLGBased`, `UsesITUR_2100TF`: none of them.

## Bitmap contexts

50. `CGBitmapContextCreate(data, width, height, bitsPerComponent, bytesPerRow, space,
    bitmapInfo)` draws into `data`, or into memory it allocates when `data` is `NULL`; with
    `NULL` data, a `bytesPerRow` of 0 lets it choose. (D1)
51. The coordinate origin is the lower left corner and y points up; the first row in memory is
    the top row. (D2)
52. The pixel formats a bitmap context accepts are a fixed list (D2, "Supported Pixel
    Formats"):

    | Space | Bits a pixel, a component | Alpha and flags |
    |---|---|---|
    | none | 8, 8 | `kCGImageAlphaOnly` |
    | grey | 8, 8 | `kCGImageAlphaNone`; `kCGImageAlphaOnly` |
    | grey | 16, 8 | `PremultipliedLast`, `NoneSkipLast` (not in D2; M2) |
    | grey | 16, 16 | `kCGImageAlphaNone` |
    | grey | 32, 32 | `kCGImageAlphaNone` with `kCGBitmapFloatComponents` |
    | RGB | 16, 5 | `kCGImageAlphaNoneSkipFirst` |
    | RGB | 32, 8 | `NoneSkipFirst`, `NoneSkipLast`, `PremultipliedFirst`, `PremultipliedLast` |
    | RGB | 64, 16 | `PremultipliedLast`, `NoneSkipLast` |
    | RGB | 128, 32 | `PremultipliedLast`, `NoneSkipLast`, each with `kCGBitmapFloatComponents` |
    | CMYK | 32, 8; 64, 16; 128, 32 float | `kCGImageAlphaNone` |

    26.3 accepts all of these and a few more (M2, `coregraphics/bitmap:format`, `format-count`):
    half-float, 16 bits a component, in grey, RGB and CMYK with the alpha of the 16-bit rows, but
    only with `kCGImageByteOrder16Little`. The extended linear sRGB space is taken with half-float
    and float only, Lab not at all, and without a space only alpha alone. The byte order is the
    default or one of the size of the unit: 16 little or big for 5 and 16 bits a component, 32
    little or big for 8 bits in 32 and for 32-bit floats; 8-bit formats of 8 and 16 bits a pixel
    take the default only. 10 bits a component were tried without the flag
    `kCGImagePixelFormatRGB101010`, which no line covers, and refused.
53. What else `coregraphics/bitmap` measured (M2):
    - With `bytesPerRow` 0 a row is the next multiple of 32 bytes (`row`). A given one must hold
      the width and be a multiple of the pixel's size: for 4 pixels of 8 bytes 32 and 40 are
      taken and 36 is not (`row-given`).
    - Memory that macOS allocates is 0 (`initial`). A width or height of 0 is refused. So is a
      width of 2^30 with 4 bytes a pixel, while a height of 2^30 is taken (`size`). Deliberate
      difference: ours refuses the sides that its rasteriser does not reach, above 2^20.
    - The matrix from user space to device space is `{1, 0, 0, -1, 0, height}`: device space has
      its first row at the top. The clip is the whole context, the interpolation quality
      `kCGInterpolationDefault` (`defaults`).
    - The byte that `NoneSkipFirst` and `NoneSkipLast` skip holds the alpha that was drawn, and
      the colour is premultiplied by it (`pixel-formats`).
    - The release callback of `CGBitmapContextCreateWithData` runs once, when the context goes,
      also while an image made from it lives, and also when `data` was `NULL` (`with-data`).
54. `CGBitmapContextCreateImage` returns an image of the context's pixels at that moment; later
    drawing does not change it. (D1; M2, `coregraphics/bitmap:image`) Its data are never at the
    context's address, and two images of one context have different data.

## Graphics state

55. A context has a stack of graphics states. `CGContextSaveGState` pushes a copy and
    `CGContextRestoreGState` pops. The state holds: the transformation matrix, the clip,
    interpolation quality, line width, join, cap, miter limit, dash, flatness, should-antialias,
    rendering intent, fill and stroke colour space and colour, alpha, font, font size,
    character spacing, text drawing mode, shadow, pattern phase, font smoothing and blend mode.
    (D1)
56. The current path is not part of the state, and neither is the text matrix. (D1; M2,
    `coregraphics/gstate:save`) Nor is what `CGContextSetAllowsAntialiasing` sets.
57. Painting a path (`FillPath`, `EOFillPath`, `StrokePath`, `DrawPath`) and clipping to it
    (`Clip`, `EOClip`) clear the current path. (D1) So do the functions that take rectangles,
    `FillRect`, `FillRects`, `StrokeRect`, `ClearRect`, `ClipToRect` and `ClipToRects`, and
    `ClipToMask`. (M2, `coregraphics/gstate:path`)
58. Defaults (D1, D2): line width 1, cap butt, join miter, miter limit 10, no dash, alpha 1,
    blend mode normal, anti-aliasing on. The fill and stroke colours are opaque black; setting a
    colour space alone makes the colour black too. (M2, `coregraphics/gstate:colors`) The default
    flatness has no getter; 0.01 draws the same circle as the default, and 1 does not (M2,
    `coregraphics/fill:circle`).
59. The context's path is kept in device space: points are transformed by the matrix in force
    when they are added, and given back through the matrix in force when they are asked for. (M2,
    `coregraphics/gstate:path`)
60. Measured by `coregraphics/gstate` (M2):
    - `TranslateCTM`, `ScaleCTM`, `RotateCTM` and `ConcatCTM` put the new operation in front of
      the matrix, as claim 28 says of `CGAffineTransform` (`ctm`).
    - With a matrix that has no inverse, points and rectangles converted to user space come back
      as they were given (`ctm`).
    - A restore with nothing saved changes nothing (`save`).
    - Painting or clipping without a path does nothing; the clip stays whole (`fill-empty`).
    - A line, curve or close with no current point adds nothing; `CGContextAddArc` begins a
      path (`no-point`).
    - The context's alpha is cut to 0 to 1, and NaN is 0 (`alpha`).

## Filling

61. `CGContextFillPath` uses the non-zero winding rule and `CGContextEOFillPath` the even-odd
    rule; an open subpath is closed first. (D1, S1 8.5.3.3)
62. With anti-aliasing on, a pixel that a shape covers in part is painted in part. (D2) By
    `coregraphics/fill` (M2):
    - **One rectangle along the axes, alone in its shape**: each side is moved to the nearest
      1/256 of a pixel, and a pixel covered `w` by `h` gets `floor(255 w h)` (`sweep-x`, `sweep-y`,
      `sweep-fine`, `sweep-width`). A column 1/64 wide gives 3, one 1/256 wide nothing (`tiny`).
    - **Every other shape**: `min(255, floor(256 a))`, with `a` the true area of the pixel that is
      inside under the fill rule (`diagonal`, `rule`, `ctm`). Half a pixel is 128 here and 127 in
      a rectangle alone.
    - It is the area of the union and not a sum: the same half twice in one path is 128 by the
      winding rule and 0 by the even-odd rule, two halves that meet are 255. In two fills they are
      190 (`overlap`), because the second is blended over the first.
    - **Without anti-aliasing** a pixel is painted whole when any positive area of it is inside;
      an edge exactly on a pixel side does not reach the next one (`aliased`). Anti-aliasing is
      off when either `CGContextSetAllowsAntialiasing` or `CGContextSetShouldAntialias` is false.
    - **Curves** are drawn as lines. A curve is halved until no coordinate of the second
      differences of its control points is above 1/16 device pixel, or the flatness when that is
      larger. This gives the measured bytes but for single steps in a few pixels (`circle`).
    - Null rectangles, and those with NaN, without width or without height, paint nothing.
      Infinite and huge ones paint all that they reach (`tiny`).
    - The colour's alpha and the context's are multiplied before anything is rounded, so either
      gives the same bytes (`alpha`), and `round(255 v)` is the byte of a component (`quantize`).
    - `CGContextClearRect` with a rectangle off the pixel sides multiplies an edge pixel by 1 -
      coverage (`clear`).

    What differs in ours is steps of 1 of 255 in 62 bytes; the host suite `coregraphics_measured`
    lists every line.
63. `CGContextClearRect` sets the pixels to transparent black whatever the clip colour and
    blend mode are, inside the clip. (D1)

## Stroking

64. A stroke paints the set of points within half the line width of the path, measured in
    user space, with caps at the ends of open subpaths and joins at corners. A miter join
    turns into a bevel when the ratio of miter length to line width is above the miter
    limit. Dash lengths are in user space and start `phase` units into the pattern. (D1, S1
    8.4.3)
65. Measured by `coregraphics/stroke` (M2):
    - A line of width 1 on a pixel side paints two rows of 127, one in the middle of a row paints
      it whole. A width of 0 paints nothing (`line`).
    - A round cap is a half circle with the constant of claim 41. A miter turns into a bevel when
      its ratio is above the limit; at the limit it is still a miter: with limit 2, a corner of 60
      degrees is one and a corner of 59.9 is not (`cap`, `join`).
    - A subpath that returns to its start without a close has two caps there; with the close it
      is the closed one, joined like its other corners (`closed`).
    - A subpath of one point, closed or with a line to the same point, paints a dot with round
      caps, a square on its corner with square caps, and nothing with butt caps. A move alone
      paints nothing (`degenerate`; S1 8.5.3.2 paints it for round caps only).
    - The phase may be negative. The pattern does not go on across the start of a closed subpath
      (`dash`; `coregraphics/path:dash`). Dash lengths, like the width, are measured under the
      matrix in force when the path is stroked, not when it was built or the dash was set.
    - Under an uneven scale the pen is stretched with the path (`scale`).
    - A stroke that crosses itself is painted once, two strokes are blended twice (`alpha`).
    - `CGContextStrokeRect` uses the join; `CGContextStrokeRectWithWidth` leaves the line width as
      it was (`rect`). `CGContextStrokeLineSegments` makes a subpath of each pair of points and
      leaves out an odd last one (`segments`).
    - Filling the path of `CGContextReplacePathWithStrokedPath` paints what the stroke would, in
      every case asked but a diagonal of width 0.5 (`replace`).

    **Strokes at most 1 pixel wide** are painted another way than by filling their outline.
    Measured by `coregraphics/hairline` (M3), the pixels the same on both architectures:
    - Each line is a parallelogram 1 pixel wide, cut along the axis that it runs less along. A
      narrower pen paints the same pixels times its width (`width`, `slope`, `offset`). A width of 0
      paints nothing.
    - Where a line goes on from another and the two run more along different axes, the second
      starts half a pixel earlier (`turn`).
    - A line adds its first and its last piece to what the lines before it left, to at most 255.
      Of its other pieces a pixel gets the larger of old and new and a quarter of the smaller.
      Subpaths make no difference; two strokes are blended (`meet`).
    - Nothing is painted half a pen outside the box of the lines (`ends`).
    - A stroke that is one line along an axis is a rectangle. Round and square caps make it longer
      by half the pen, and one point with such caps is a square. Everywhere else caps and joins
      have no effect (`ends`, `join`).
    - A matrix that makes the pen an ellipse, by a scale or a skew, gets the filled outline, and so
      does a width above 1, if only by 0.001 (`matrix`, `width`).
    - Without anti-aliasing a line paints one pixel for each column, or row if it is steeper, that it
      touches (`aliased`).
    - Dashes of 1/100 pixel with gaps as long give a line of half the coverage, and those of 1/2
      are painted one by one (`dash`). We change at a period of 0.045; where macOS does is not
      measured.

    `src/raster/thin.h` has the rule in full. What it does not give, each listed in
    `Tests/host/coregraphics_measured/differences.txt`:
    - Steps of 1, seldom 2, in sloped lines.
    - Lines shorter than about 3/4 pixel paint more than their length. Ours has a formula fitted to
      the measured ones, which leaves up to 41 of 255 in curves of many short pieces (`parts`,
      `arc`, `curve`).
    - In some first pieces of a line macOS multiplies one pixel by the covered part of its column
      twice, which leaves it too light by up to 44. We do not follow that.
    - A sharp turn that crosses its own start differs in three pixels (`meet`).
    - Several points with round caps in one stroke, or a point beside lines: not asked. Ours paints
      none of those points.

    Ours also differs from macOS where a curve has a cusp or a loop (`curve`; `cusp` of `hairline`):
    the rule by which macOS cuts the outline of such curves is not known. Ours has up to 60
    elements where macOS has 14 to 30, and the sum of the pixels differs by at most 4 %.

## Clipping

66. The clip is a region of device space. `CGContextClip` and `EOClip` intersect it with the
    current path, `ClipToRect` and `ClipToRects` with rectangles, `ClipToMask` with an image
    used as coverage. A clip only shrinks until the state is restored; `CGContextResetClip`
    sets it back to the whole context. (D1)
67. `CGContextGetClipBoundingBox` returns a box of the clip in user space. (D1)
68. What follows was measured by `coregraphics/clip` (R309) on macOS 26.6.2 (M3). macOS 27.3.1 printed
    the same lines, and nothing measured on 26.3 speaks against them. Where it says so below, the
    arm64 library of 26.6.2 ends the program with signal 11; its x86_64 library and both of 27.3.1
    answer. Ours gives their answer on every processor and does not copy the crash.
    - Clip edges are smoothed when anti-aliasing is on while the clip is set; its state at the
      fill does not change them. Without it a rectangle grows to whole pixels (`rect`). A shape
      clipped to and then filled over gives the bytes of a direct fill (`path`, `ctm`).
    - Rectangles, also those given as a path, cut each other as rectangles: half a pixel twice is
      127 and not 63, and its two halves leave 0. Other shapes multiply: a slanted half twice is 63
      (`product`). In one call rectangles are one shape (`rects`).
    - A filled rectangle is first cut to the clip's rectangle, and its coverage is then multiplied
      by the clip's: on a clip of half a pixel the same half gives 63, the other half 0, and the half
      in the middle 31. A fill that holds all of the clip gives the clip's own 127 (`product`).
      The same for `CGContextClearRect`, and other shapes cut by a rectangle inside a pixel:
      not measured.
    - The box of claim 67 is not rounded: it is that of the outlines. It is there when nothing is
      left of the pixels, as for a rectangle without area or a path that is a line, and
      `CGRectNull` when two rectangles do not meet (`box`, `empty`). With curves: not measured beyond
      circles.
    - A null rectangle, one with a NaN and no rectangle at all leave the clip as it is (`empty`,
      `rects`). So do `CGContextClip` and `CGContextEOClip` without a path, and `CGContextClipToRects`
      with NULL and a count of 0; those three are the signals on arm64.
    - `CGContextClipToMask` at 1:1: a grey image gives its samples, an image mask 255 minus them,
      an image with alpha its alpha, whatever its colours are (`mask-alpha`). In one layout,
      premultiplied RGBA, the last of four pixels got the value of the third, in both orders of the
      alphas; straight RGBA and grey with alpha, in the same probe, did not. That is a fault of that
      path in macOS; ours takes the pixel's own alpha. Scaled masks are smoothed, and edges inside a
      pixel too. NULL leaves the clip as it is (`mask`). On arm64 the masks made from a whole grey,
      RGBA or grey-with-alpha image are signals.

## Compositing

69. A painted colour `S` with alpha `Sa` is combined with the pixel `D`, `Da` under the blend
    mode. D1 gives, for premultiplied values: normal `R = S + D (1 - Sa)`; clear `R = 0`; copy
    `R = S`; source in `R = S Da`; source out `R = S (1 - Da)`; source atop
    `R = S Da + D (1 - Sa)`; destination over `R = S (1 - Da) + D`; destination in
    `R = D Sa`; destination out `R = D (1 - Sa)`; destination atop `R = S (1 - Da) + D Sa`;
    XOR `R = S (1 - Da) + D (1 - Sa)`; plus lighter `R = min(1, S + D)`. For plus darker D1
    prints `R = MAX(0, (1 - D) + (1 - S))`, which as written is never below 0. What is stored is
    `R = max(0, Ra - (Sa - S) - (Da - D))` with `Ra = min(1, Sa + Da)`. Every result of these
    modes is within half a step of its formula. (M2, `coregraphics/blend:mode`)
70. Multiply, screen, overlay, darken, lighten, colour dodge, colour burn, soft light, hard
    light, difference, exclusion, hue, saturation, colour and luminosity are the PDF blend
    modes. (D1, S1 11.3.5) The stored results are within 1.2 steps of S6's formulas but for three
    modes (M2, `coregraphics/blend:mode`):
    - soft light is `b + (2 s - 1) b (1 - b)` for every `s`, also above 1/2;
    - colour dodge `b / (1 - s)` and colour burn `1 - (1 - b) / s` are not cut to 0 to 1 by
      themselves; only the finished premultiplied component is, to 0 and to the result's alpha.
71. The arithmetic of 8-bit contexts (M2, `coregraphics/blend`). A colour becomes
    `round(component * alpha * 255)`. Values are blended as the context stores them, not as
    linear light (`space`). With `k` the coverage from 0 to 255, `s` and `a` the source's byte and
    alpha, `d` the stored byte, `/` without the fraction, and `mul(x, y)` the nearest to
    `x y / 255`:
    - RGB, normal, `a` below 255: `(s k + d (255 - mul(a, k)) + 127) / 255` (`over-rgba`,
      `copy-clear`);
    - RGB, normal with `a` 255, and copy: `(s k + d (255 - k)) / 255` (`copy-clear`);
    - clear: `mul(d, 255 - k)` (`copy-clear`);
    - one byte a pixel, normal, with `mul_up` the next whole number that is not below
      `x y / 255`: `mul_up(s, k) + d (255 - mul_up(a, k)) / 255` (`over-gray`, `over-table`,
      `cover-alpha`).

    So coverage other than 255 mixes copy and clear with what was there. These rules give every
    arm64 line of the checks named. The x86_64 lines under Rosetta differ by 1 in 8 lines, where a
    translucent colour covers a pixel in part. Not measured: partial coverage in grey and in grey
    with alpha, and copy with partial coverage in one byte. The formulas for 16-bit and float
    contexts (`deep`) are left to phase 5, and the rounding of the other modes to the phase that
    adds them.

## Images

72. `CGImageCreate` describes pixels that a data provider supplies: width, height, bits a
    component and a pixel, bytes a row, colour space, bitmap info, an optional decode array,
    whether to interpolate, and a rendering intent. `CGImageMaskCreate` makes a mask: one
    component, painted with the fill colour, where a sample of 0 paints fully. (D1)
73. `CGContextDrawImage` scales the image into the given rectangle of user space. (D1) In a
    context whose y points up the image is upright. (D2)
74. `CGImageCreateWithImageInRect` returns the part inside the rectangle, after the rectangle
    is made integral and cut to the image; it is `NULL` when nothing is left. (D1)
75. Measured by `coregraphics/image` (M2). Images are drawn from phase 5 on; these are for it.
    - `CGImageCreate` takes 1, 2, 4, 8, 16 and 32 bits a component, and the bits a pixel must be
      those of the components and the alpha together, no more. Five bits are taken in 16 with
      `NoneSkipFirst` only, and `kCGImagePixelFormatRGB555` is then added to the bitmap info. The
      byte order is the default or one of the unit: the component of 16 or 32 bits, else the
      pixel of 16 or 32 bits. Components of 16 and 32 bits may be floats, and a float without
      a byte order is given the big one. A row may have any length that holds the bits of its
      pixels. Refused are a width or height of 0, no provider, and a provider with too few bytes.
      236 of 957 combinations were made (`create`, `create-count`, `provider-short`). Deliberate
      difference: ours refuses a side above 2^30.
    - A copy is a new object with the same provider. `CGImageCreateCopyWithColorSpace` with the
      image's own space returns the image, and refuses a space with another number of components
      and `NULL` (`copy`).
    - `CGImageCreateWithImageInRect` of the whole or more returns the image itself (`crop`).
    - A draw at the image's own size stores its bytes; alpha that is not premultiplied is
      multiplied in by `mul` of claim 71. Grey of 16 bits gives the nearest byte
      (`draw-exact`).
    - A decode array `{d0, d1}` of an 8-bit grey image gave `(v - d0) / (d1 - d0)`, the inverse of
      what S1 8.9.5.2 says: with `{0, 0.5}`, 64 became 128 (`decode`).
    - An image mask paints with `1 - sample`, a grey image used as a mask with the sample itself
      (`mask`).
    - The default quality gives the bytes of the high one in every case asked. An image
      moved by quarters of a pixel in x snaps to whole pixels with `kCGInterpolationNone` and is
      interpolated with the others. The edge of a scaled image is
      anti-aliased like a rectangle's (`scale-down`, `subpixel`, `edge`).
    - Images are converted to the context's space; the rendering intent made no difference between
      sRGB and Display P3 (`colorspace`).
    - Pending-probe: the filter that enlarges. All 55 rows of `scale-up` are 0 for every quality,
      which is no filter; the probe has to be looked at first.

## Data providers and consumers

76. A provider is sequential (`getBytes`, `skipForward`, `rewind`, `releaseInfo`) or direct
    (`getBytePointer`, `releaseBytePointer`, `getBytesAtPosition`, `releaseInfo`), or wraps
    memory, a `CFData`, a file name or a URL. `CGDataProviderCopyData` returns all its bytes.
    A consumer has `putBytes` and `releaseConsumer`, or wraps a `CFMutableData` or a URL. (D1)
77. Measured by `coregraphics/data` (M2):
    - `CGDataProviderCopyData` of a sequential provider calls `rewind`, asks `getBytes` for 65536
      bytes, then for what is left of those 65536 until one call returns 0, and calls `rewind`
      again. It does all of that again for each copy (`sequential`).
    - A direct provider with `getBytePointer` lends its memory: the data object has the same
      address, and `releaseBytePointer` is called when that object is released. One with only
      `getBytesAtPosition` is asked for everything at once (`direct`).
    - The data object of `CGDataProviderCreateWithData` has the caller's address too, and the
      release callback runs when the provider and the images on it are gone (`with-data`).
    - `CopyData` of a `CFData` provider returns another object with the same bytes. For a mutable
      one, a byte changed later shows in the copies, earlier ones too, and a greater length does
      not (`cfdata`). Deliberate difference: ours copies a mutable `CFData` when the provider is
      made.
    - A missing file and an empty one give no provider (`file`). Deliberate difference: ours
      refuses what is not a regular file.
    - `CGDataProviderGetInfo` returns the info that was given, and for a `CFData` provider that
      object; for memory and files it is something of macOS's own (`info`).
    - Drawing an image reads a sequential provider once, a row at a time, and keeps the bytes for
      the next drawing (`sequential`).
    - The consumer's release callback runs when its PDF context closes, before the context is
      released (`consumer`).
    - Pending-probe: an image on a provider with only `getBytesAtPosition`. The arm64 program ended
      with a signal when it was drawn; the x86_64 one read it row by row (`direct`).

## Later phases

What the documentation states is enough to plan these; nothing about their results is
measured, and each gets its own section here, with its probes, in the change that starts the
phase.

- **Gradients and shadings** (D1, S1 8.7.4, 7.10): `CGGradient` with colour stops,
  `CGContextDrawLinearGradient`, `DrawRadialGradient`, conic gradients, `CGShading` with a
  `CGFunction`, extension before the start and after the end. Measured are two sums of
  `coregraphics/speed` (M2), from red over green to blue on 1024 by 1024 pixels:
  - `gradient-radial`, radius 512, paints 823592 pixels. That is the number of pixels whose middle is
    at most 512 from the centre, so the colour is that of the middle and the edge of a circle is not
    smoothed.
  - In `gradient-linear` all bytes together are 226 less than 510 for each pixel, and in
    `gradient-radial` they are 151 less than 510 for each painted one. Rounding every byte down or up would miss by
    more than 800000, so bytes are rounded to the nearest, or close to it.
  - The linear sum is the same on arm64 and x86_64; the radial one differs by 1.

  `coregraphics/gradient` (R319, M3) gives the rest. Both processors print the same bytes but for the
  case `inside-touching`.
  - **Table** (`steps`, `function`). A gradient has a table of `n` colours: its length in pixels and two
    more, rounded up to a multiple of 16, at most 4096. Colour `i` is that of the place
    `(i - 1/2) / (n - 2)` in single precision, and a pixel at place `t` has the colour
    `ceil(t (n - 2))`. The first and the last colour are those beyond the ends. The length between two
    circles is the distance of their centres and the difference of their radii together. Under a
    matrix that turns or slants, `n` was 144 for a length below 14, as for 128 pixels (`matrix`); ours takes
    the longer of 128 and the length. How lengths count under a matrix that only scales: not measured
    for circles.
  - The table stays in the `CGGradient` or `CGShading` and is used again when it is long enough, also for
    a shorter gradient. So a function is called `n` times by the first drawing and not at all by the
    second.
  - **Dithering** (`steps`). Along a line and between circles a value is not rounded: a threshold is
    added that depends on the column and row, each modulo 16, and is the same for all channels of the
    pixel, and the fraction is dropped. 0 and 255 stay. Ours has thresholds of its own (ADR-907), so a
    byte can be one step from macOS's.
  - **Colours** (`alpha`, `space`). Components are limited to the space, then mixed in the gradient's
    space with the alpha as one more number, not multiplied in, then converted. Without a space,
    `CGGradientCreateWithColors` mixes in one that is not sRGB: open, phase 6.
  - **Stops** (`stops`). They are sorted, those at one place keep their order, and of these the first has
    the place. A place outside 0 to 1 gives NULL, as does one colour without a place. A place that is
    NaN is taken, and the gradient paints nothing (`wrong`).
  - **Ends** (`ends`, `circles`). A pixel whose middle is at an end is painted. A line without a length is
    as one that ends one unit further right. Two equal circles part the plane into before the start,
    inside, and after the end. The sign of a radius does not count. Where several circles pass a
    pixel the last one is on top.
  - **Around a point** (`conic`). From the x axis towards the y axis, without dithering. On the last
    1/142 of the turn the last colour goes over into the first. macOS's colours are up to 5 steps
    from those of the exact angle, and its opaque pixels have alpha 254; ours are exact, with 255.
  - **State** (`state`). Clip, alpha and blend mode count, the current path does not and stays.
  - **Functions** (`function`). The place is mapped to the domain and limited to it; without a domain
    it goes from just below 0 to just above 1. A function may leave out the alpha, which is then 1.
- **Patterns** (D1, S1 8.7.3). Documented: a coloured pattern brings its own colours and takes one
  number, the alpha; a stencil takes the numbers of its base space and an alpha; the pattern's matrix
  does not follow the matrix of the moment; no distortion lets the space between cells differ by up
  to a pixel, constant spacing stretches the cell instead. Measured (M2): a
  pattern space without a base is a new object each time, has the model `Pattern`, no components and the name
  `kCGColorSpaceColoredPattern`, and is not for output (`coregraphics/color:space`, `space-made`,
  `space-flags`); a pattern describes itself as `<CGPattern 0x...>` (`coregraphics/types:description`).
  Pending-probe: R320 `coregraphics/pattern`. Until it has run, these are choices of ours and not claims about macOS:
  - which patterns, spaces and colours are refused, and that two pattern spaces with the same base
    are equal;
  - how often the code of a cell is called, and what it sees of its context;
  - that the phase is in device space;
  - that the left and lower side of a cell go to the nearest whole pixel, that both constant
    spacings are the same, and that turned cells are not moved (`src/paint/tiling.h`);
  - how colour and alpha are rounded in a stencil and in a pattern with an alpha below 1.
- **Transparency layers, shadows, layers** (D1, D2): a transparency layer is painted as one
  object with the state's alpha, blend mode and shadow; a shadow's offset is in base space
  and is not changed by the matrix. Not measured: what blur a given radius is. Planned: R321
  `coregraphics/layer`.
- **Fonts and glyphs** (D1, S7): `CGFont` reads font data; the context draws glyphs at
  positions. Planned: R322 `coregraphics/font`, with an openly licensed font file. Measured
  through `CTFont` on macOS 26.3, not through `CGFont` (`coretext/font:metrics` and
  `:bounding-box`, `20270101T190506Z-Mac15,6-25D125-disk.txt`): ascent, descent, leading and the
  y edges of the bounding box are divided by the units per em, rounded to the nearest 1/65536
  and then multiplied by the size; the x edges, underline, cap height and x-height are not
  rounded.
- **PDF** (D1, S1): `CGPDFDocument` reads, `CGPDFContext` writes. Planned: R323
  `coregraphics/pdf-read`, R324 `coregraphics/pdf-write`.
- **PNG and JPEG providers** (D1, S8). Planned: R325 `coregraphics/image-file`.
- **Path set operations** (D1). Planned: R326 `coregraphics/path-set`.
- **Displays, windows, events** (D1): the claims of `Docs/spec/windowserver.md` (R18 to R25,
  R90 to R94) already cover much of what the window server does. Planned: R327
  `coregraphics/display`, R328 `coregraphics/event`.
- **Very many dashes in one stroke**: what is painted and how long it takes. Pending-probe: R329
  `coregraphics/dashes`.

## Tests

- Every probe of the group becomes a test: the same program is built against GRAPHYX's
  headers, run on GRAPHYX, and its lines are compared with the results file. Lines that the
  design declares ours (for instance the bytes of an ICC profile) are left out by name.
- The host suites check the lines of M2 that phase 1 has to give, beside the values that follow
  from the standards above and from the documented rules (design, "Tests").

## Open points

What is marked pending-probe above, or open, and what it waits for:

1. Gradients: a shorter line after a longer one under each kind of matrix, circles under a matrix that
   scales, and the space that colours are mixed in when none is given: R314 `coregraphics/table`.
2. Strokes (claim 65): where macOS cuts the outline of a curve with a cusp or a loop, what a line
   shorter than 3/4 pixel paints, several points in one thin stroke, and from which length on
   fine dashes are painted one by one: R315 `coregraphics/outline`.
3. Conversions to and from CMYK (claim 44): the probe ended with a signal. They belong to phase 6.
4. The filter that enlarges images (claim 75) and images on a provider that only reads at a
   position (claim 77): R316 `coregraphics/enlarge`, before phase 5 and before mask clips.
5. What code decodes PNG and JPEG (claim 5), before phase 6, and which header defines `CGVector`
   and the transform types (claim 7): the probe's search has to see a macro before the name.
6. The values of `kCGEncodingFontSpecific` and `kCGEncodingMacRoman`, and the layouts of
   `CGContentToneMappingInfo` and `CGBitmapParameters`: not asked ("Headers").
7. Partial coverage in grey, copy in one byte (claim 71), and the pixels of a gradient under partial
   coverage: R317 `coregraphics/partial`.
8. All of it on 26.5 itself, and on an Intel Mac. The lines are of 26.3 on arm64; the x86_64 ones
   come from Rosetta and settle no claim about an Intel Mac.

`coregraphics/speed` has the times of 33 scenes on that Mac (M2), the numbers that GRAPHYX has to
beat (design, "Performance").
