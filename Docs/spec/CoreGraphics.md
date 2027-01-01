<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreGraphics 26.5

The parity target is macOS 26.5's `CoreGraphics.framework` on x86_64 and arm64: the library
that programs link as
`/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics`, with the same
public names, binary interface, object behavior and drawing results.

This document says what macOS does and where each statement comes from. How GRAPHYX builds
it is in [../design/COREGRAPHICS.md](../design/COREGRAPHICS.md); why, in ADR-890 to ADR-906.
The names are listed in [CoreGraphics-exports.md](CoreGraphics-exports.md).

Phase 0 is this text, the design, the ADRs and the probes. It adds no framework code. No
probe of the `coregraphics` group has run yet, so every statement about what macOS does at
run time that the documentation does not make is `pending-probe` and names the line that
settles it. A pixel value, a rounding rule or an element list that is not measured is
called "not measured" here, and the implementation's own rule for it is in the design, marked
as ours.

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
| O- | none yet: R300 to R312 and R318 are open (`Tests/probes/REQUESTS.md`) |

## What Apple ships

1. The library's install name is the path above and its framework version is `A`. (D1) Its
   current version is 1965.6.3 and its compatibility version 64.0.0. (M1)
2. CoreGraphics holds two things under one name. The first is Quartz 2D: geometry, colour,
   paths, images, contexts, PDF and fonts. The second is "Quartz Display Services" and "Quartz
   Event Services": displays, windows and events, which talk to the window server. (D1)
3. Which library holds the code of the second part is pending-probe
   `coregraphics/library:owner`. Our window server's client half is SkyLight (ADR-400), so the
   question decides only whether those names are functions of CoreGraphics that call SkyLight
   or names that CoreGraphics passes on.
4. CoreGraphics re-exports no library. It links 25: SkyLight upward, and among the others
   CoreFoundation, Foundation, libobjc, libSystem, Accelerate, IOSurface, CFNetwork, Security,
   CoreServices, libicucore, libxml2, libz, libc++, `FontServices.framework/libFontParser.dylib`
   and Swift's libraries. (M1)
5. `CGImageSource` and `CGImageDestination` are ImageIO's, a framework of its own (D5).
   CoreGraphics itself has only `CGImageCreateWithPNGDataProvider` and
   `CGImageCreateWithJPEGDataProvider` for files (D1). Which library decodes for them is
   pending-probe `coregraphics/library:owner`.
6. Programs written in Swift import names of the module `CoreGraphics` from this library (I2:
   38 names such as the `CGPath` and `CGContext` extensions). They are the Swift overlay. How
   many there are is pending-probe `coregraphics/library:swift-count`.
7. `CGFloat`, `CGPoint`, `CGSize` and `CGRect` are defined in `CoreFoundation/CFCGTypes.h`
   (D3, ADR-328). Whether `CGVector`, `CGRectEdge`, `CGAffineTransform` and
   `CGAffineTransformComponents` are defined there too is pending-probe
   `coregraphics/library:type-home`.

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
| `CGBitmapContext.h` | contexts that draw into memory | 1 (8-bit grey, alpha and RGB), 5 (16-bit and float) |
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

The numbers of enumerators are pending-probe `coregraphics/types:enum`. Apple's current pages name
them and mostly do not print their values; those in our headers follow the older public reference as
remembered, and none is settled before that probe has run. It asks for all but two,
`kCGEncodingFontSpecific` and `kCGEncodingMacRoman`. Enumerators whose value was not even
remembered are left out of the headers, and so are the layouts of `CGContentToneMappingInfo` and
`CGBitmapParameters`.

The header set of the 26.5 SDK is pending-probe `coregraphics/library:header`; a header found
there and missing here is added to this table before it is written.

## Types and binary interface

8. `CGFloat` is `double` on both targets; `CGFLOAT_IS_DOUBLE` is 1. (D3)
9. Layouts, in bytes: `CGPoint {x, y}` 16; `CGSize {width, height}` 16; `CGVector {dx, dy}`
   16; `CGRect {origin, size}` 32; `CGAffineTransform {a, b, c, d, tx, ty}` 48;
   `CGAffineTransformComponents {scale: CGSize, horizontalShear, rotation, translation:
   CGVector}` 48. All fields are `CGFloat`, alignment 8. (D1, D3; confirmed by
   pending-probe `coregraphics/types:layout`)
10. The compiler derives how they are passed from those definitions: on arm64 a `CGPoint`,
    `CGSize`, `CGVector` and `CGRect` travel in two and four floating-point registers and a
    `CGAffineTransform` by reference; on x86_64 a `CGPoint` travels in two SSE registers and a
    `CGRect` and a `CGAffineTransform` in memory. Nothing of ours decides this; the layouts
    must be exact, and the struct names too, because the name is in the Objective-C type
    encoding (ADR-328).
11. `CGRectZero`, `CGPointZero`, `CGSizeZero`, `CGRectNull`, `CGRectInfinite` and
    `CGAffineTransformIdentity` are exported constants, not macros. (D1) `CGRectNull` and
    `CGRectInfinite` have documented meaning and undocumented bits: pending-probe
    `coregraphics/types:constant`.
12. Every enumerator's value is part of the interface. The header values come from D1 and are
    confirmed by pending-probe `coregraphics/types:enum` before PR 1 merges; a value that D1
    does not state stays out of the header until then (ADR-310).
13. These are Core Foundation types with a public `GetTypeID` function: `CGColor`,
    `CGColorSpace`, `CGPath`, `CGImage`, `CGContext`, `CGDataProvider`, `CGDataConsumer`,
    `CGFont`, `CGGradient`, `CGShading`, `CGFunction`, `CGPattern`, `CGLayer`,
    `CGPDFDocument`, `CGPDFPage`, `CGColorConversionInfo`, `CGDisplayMode`, `CGEvent`,
    `CGEventSource`, `CGPSConverter`, `CGDisplayStream`. (D1) `CFRetain`, `CFRelease`,
    `CFEqual`, `CFHash` and `CFCopyDescription` work on them. What `CFEqual`, `CFHash`,
    `CFCopyTypeIDDescription` and `CFCopyDescription` answer is pending-probe
    `coregraphics/types:type-id`, `description` and `equal-hash`.
14. `CGPDFObjectRef`, `CGPDFDictionaryRef`, `CGPDFArrayRef`, `CGPDFStreamRef` and
    `CGPDFStringRef` are not Core Foundation types: the document owns them and they have no
    retain or release function. `CGPDFScanner`, `CGPDFContentStream` and `CGPDFOperatorTable`
    have their own retain and release functions and no `GetTypeID`. (D1)
15. Each type's `Retain` and `Release` function takes `NULL` and does nothing. (D1: "does not
    cause an error if the parameter is NULL"; pending-probe `coregraphics/types:null` for the
    getters, which D1 does not cover)
16. An immutable object may be used from several threads at once; a context and a mutable
    path belong to one thread at a time. (D4)

## Geometry

17. A rectangle may have a negative width or height; it then describes the same region as its
    standard form, and every function takes the standard form first. `CGRectStandardize`
    returns it. (D1)
18. `CGRectGetMinX`, `MidX`, `MaxX`, `MinY`, `MidY`, `MaxY`, `Width` and `Height` answer for
    the standard form. (D1)
19. `CGRectIsNull` is true for `CGRectNull` only; `CGRectIsEmpty` is true for a null rectangle
    and for one whose width or height is 0. (D1)
20. `CGRectIntersection` returns `CGRectNull` when the two do not intersect; `CGRectUnion`
    returns the other rectangle when one is null. (D1)
21. `CGRectContainsPoint` counts the minimum X and minimum Y edges as inside and the maximum
    edges as outside. (D1)
22. `CGRectIntegral` returns the smallest rectangle with integer origin and size that
    contains the source. (D1)
23. `CGRectInset` returns `CGRectNull` when the insets would leave a negative width or
    height; a null rectangle stays null under `CGRectInset` and `CGRectOffset`. (D1)
24. `CGRectDivide` cuts `amount` from the named edge into `slice` and leaves the rest in
    `remainder`. (D1)
25. The dictionary forms have the keys `X`, `Y`, `Width`, `Height`. (D1) The number type of
    the values, and what the `MakeWithDictionaryRepresentation` functions do with a wrong
    dictionary, are pending-probe `coregraphics/geometry:dictionary`.
26. Not stated by D1 and pending-probe `coregraphics/geometry`, by check: results for NaN and
    infinite fields (`rect-get`, `rect-is`, `rect-union`, `rect-intersection`,
    `rect-integral`), for `CGRectInfinite` (`rect-inset`, `rect-offset`, `rect-union`),
    whether touching rectangles intersect (`rect-intersects`), whether an empty rectangle is
    contained (`rect-contains-rect`), amounts beyond the rectangle (`rect-divide`), and
    whether `CGRectEqualToRect` compares standard forms (`rect-equal`).

### Affine transforms

27. A transform maps `x' = a x + c y + tx`, `y' = b x + d y + ty`. (D1)
28. `CGAffineTransformConcat(t1, t2)` is the matrix product `t1 * t2`: `t1` is applied to a
    point first. `CGAffineTransformTranslate`, `Scale` and `Rotate` multiply the new matrix in
    front of `t`, so the new operation is applied to a point first. (D1)
29. `CGAffineTransformMakeRotation(angle)` is `{cos, sin, -sin, cos, 0, 0}`. (D1) Whether the
    entries for multiples of a quarter turn are exact is pending-probe
    `coregraphics/geometry:transform-make`.
30. `CGAffineTransformInvert` returns its argument unchanged when the matrix cannot be
    inverted. (D1) The determinant at which that starts is pending-probe
    `coregraphics/geometry:transform-invert`.
31. `CGRectApplyAffineTransform` returns the smallest rectangle that contains the four
    transformed corners. (D1) Null and infinite rectangles: pending-probe
    `coregraphics/geometry:transform-apply`.
32. `CGAffineTransformDecompose` and `CGAffineTransformMakeWithComponents` exist from macOS
    13. (D1) The decomposition's convention is pending-probe
    `coregraphics/geometry:transform-decompose`.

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
    corner height of at most half its height. (D1)
38. `CGPathContainsPoint` uses the even-odd rule when `eoFill` is true and the winding rule
    otherwise, and treats an open subpath as closed. (D1)
39. `CGPathCreateCopyByDashingPath` and `CGPathCreateCopyByStrokingPath` return new paths;
    the stroked one is such that filling it draws what stroking the original would. (D1)
40. `CGPathCreateCopyByFlattening` and the nine set functions (`ByNormalizing`,
    `ByUnioningPath`, `ByIntersectingPath`, `BySubtractingPath`,
    `BySymmetricDifferenceOfPath`, `OfLineBySubtractingPath`, `OfLineByIntersectingPath`,
    `CGPathCreateSeparateComponents`, `CGPathIntersectsPath`) exist from macOS 13. (D1)
41. Not stated by D1 and pending-probe `coregraphics/path`, by check. The element list of
    every builder: where a rectangle, an ellipse and a rounded rectangle start and which way
    they run, how many curves an arc becomes and with which control points (`build`, `arc`).
    What follows a close: the current point, and whether the next element gets a move
    (`build`, `current`). Two moves in a row, a line with no current point (`build`).
    `CGPathIsRect` (`is-rect`). A point exactly on an edge or a corner (`contains`).
    `CGPathEqualToPath` (`equal`). The element lists of dashed, stroked and flattened copies
    (`dash`, `stroke`, `flatten`). NaN and infinite coordinates (`nan`).

A stroked or flattened copy is matched by geometry, within the flatness, and not element for
element, unless the probe shows a list simple enough to be a rule.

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
    | `kCGColorSpaceGenericGrayGamma2_2` | grey, D65 white, exponent 2.2 (D1) |
    | `kCGColorSpaceLinearGray`, `kCGColorSpaceExtendedGray`, `kCGColorSpaceExtendedLinearGray` | grey, linear and extended forms (D1) |

44. `CGColorSpaceCreateDeviceRGB`, `DeviceGray` and `DeviceCMYK` return device colour spaces.
    (D1) Which calibrated space macOS treats each as when it converts is pending-probe
    `coregraphics/color:match` (cases `DeviceRGB-sRGB`, `DeviceGray-GenericGrayGamma2_2`).
45. `CGColorCreateCopyByMatchingToColorSpace` converts a colour to another space with a
    rendering intent. (D1) The converted values are pending-probe `coregraphics/color:match`
    and the transfer curves `coregraphics/color:ramp`. Until they are observed, the values
    that follow from S2, S3, S4 and S9 are the reference (design, "Colour").
46. A colour's components are kept as given, also outside 0 to 1: pending-probe
    `coregraphics/color:color`.
47. `CGColorGetConstantColor` knows `kCGColorBlack`, `kCGColorWhite` and `kCGColorClear`.
    (D1)
48. `CGColorSpaceCopyICCData` returns a profile for a space that has one. (D1) GRAPHYX ships
    no Apple profile: the bytes it returns are a profile that GRAPHYX writes from the
    definitions above (ADR-898). Only whether macOS returns data at all is measured
    (`coregraphics/color:space`, a length).
49. What an 8-bit context stores for a colour (`coregraphics/color:draw8`), and the flags
    `CGColorSpaceIsWideGamutRGB`, `UsesExtendedRange`, `SupportsOutput`, `IsPQBased`,
    `IsHLGBased` and `UsesITUR_2100TF` of each space (`coregraphics/color:space`), are
    pending-probe.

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
    | grey | 16, 16 | `kCGImageAlphaNone` |
    | grey | 32, 32 | `kCGImageAlphaNone` with `kCGBitmapFloatComponents` |
    | RGB | 16, 5 | `kCGImageAlphaNoneSkipFirst` |
    | RGB | 32, 8 | `NoneSkipFirst`, `NoneSkipLast`, `PremultipliedFirst`, `PremultipliedLast` |
    | RGB | 64, 16 | `PremultipliedLast`, `NoneSkipLast` |
    | RGB | 128, 32 | `PremultipliedLast`, `NoneSkipLast`, each with `kCGBitmapFloatComponents` |
    | CMYK | 32, 8; 64, 16; 128, 32 float | `kCGImageAlphaNone` |

    D2 is older than macOS 26. The list that 26.5 accepts, with half-float and 10-bit formats
    and the byte orders, is pending-probe `coregraphics/bitmap:format`.
53. Pending-probe `coregraphics/bitmap`: the row length macOS chooses (`row`), the first
    contents of memory it allocated (`initial`), sizes of 0 (`size`), the defaults of a new
    context (`defaults`), what each format stores for one colour (`pixel-formats`).
54. `CGBitmapContextCreateImage` returns an image of the context's pixels at that moment; later
    drawing does not change it. (D1: it is a copy, which may be made lazily;
    pending-probe `coregraphics/bitmap:image`)

## Graphics state

55. A context has a stack of graphics states. `CGContextSaveGState` pushes a copy and
    `CGContextRestoreGState` pops. The state holds: the transformation matrix, the clip,
    interpolation quality, line width, join, cap, miter limit, dash, flatness, should-antialias,
    rendering intent, fill and stroke colour space and colour, alpha, font, font size,
    character spacing, text drawing mode, shadow, pattern phase, font smoothing and blend mode.
    (D1)
56. The current path is not part of the state, and neither is the text matrix. (D1)
57. Painting a path (`FillPath`, `EOFillPath`, `StrokePath`, `DrawPath`) and clipping to it
    (`Clip`, `EOClip`) clear the current path. (D1)
58. Defaults (D1, D2): line width 1, cap butt, join miter, miter limit 10, no dash, alpha 1,
    blend mode normal, anti-aliasing on. The default colours and flatness are pending-probe
    `coregraphics/gstate:colors` and `coregraphics/fill:circle`.
59. The context's path is kept in device space: points are transformed by the matrix in force
    when they are added: pending-probe `coregraphics/gstate:path`.
60. Pending-probe `coregraphics/gstate`: the order in which `TranslateCTM`, `ScaleCTM`,
    `RotateCTM` and `ConcatCTM` multiply (`ctm`; D1 gives it for `CGAffineTransform`), a
    restore with nothing saved (`save`), painting with no path (`fill-empty`), adding to a
    path with no current point (`no-point`), alpha outside 0 to 1 (`alpha`).

## Filling

61. `CGContextFillPath` uses the non-zero winding rule and `CGContextEOFillPath` the even-odd
    rule; an open subpath is closed first. (D1, S1 8.5.3.3)
62. With anti-aliasing on, a pixel that a shape covers in part is painted in part. (D2) The
    exact value is not documented. All of these are pending-probe `coregraphics/fill`:
    - coverage of an edge pixel against the edge's position, and how finely a position is
      read (`sweep-x`, `sweep-y`, `sweep-fine`);
    - whether a pixel covered `w` by `h` gets `w * h`, and the rounding to 8 bits
      (`sweep-width`);
    - slanted edges (`diagonal`);
    - two edges of one path in one pixel: whether coverage is of the union or a sum
      (`overlap`);
    - without anti-aliasing: which pixels are painted, and the tie when an edge passes through
      a pixel centre (`aliased`);
    - whether flatness changes a fill (`circle`);
    - shapes smaller than a pixel, empty, null, infinite and NaN rectangles (`tiny`);
    - how coverage, the colour's alpha and the context's alpha multiply and round (`alpha`);
    - how a component becomes 8 bits (`quantize`);
    - `CGContextClearRect` with a rectangle that is not on pixel edges (`clear`).
63. `CGContextClearRect` sets the pixels to transparent black whatever the clip colour and
    blend mode are, inside the clip. (D1)

## Stroking

64. A stroke paints the set of points within half the line width of the path, measured in
    user space, with caps at the ends of open subpaths and joins at corners. A miter join
    turns into a bevel when the ratio of miter length to line width is above the miter
    limit. Dash lengths are in user space and start `phase` units into the pattern. (D1, S1
    8.4.3)
65. Pending-probe `coregraphics/stroke`: a line on a pixel boundary and on a pixel centre, and
    a width of 0 (`line`); caps (`cap`); joins and the exact miter threshold (`join`); where a
    closed subpath and a subpath that only returns to its start differ (`closed`); a subpath
    of one point with each cap (`degenerate`; S1 8.5.3.2 paints it for round caps only);
    dashes, their phase, and whether a dash goes on across the start of a closed subpath
    (`dash`); a pen under an uneven scale (`scale`); a stroke that crosses itself with alpha
    below 1 (`alpha`: S1 says it is painted once).

## Clipping

66. The clip is a region of device space. `CGContextClip` and `EOClip` intersect it with the
    current path, `ClipToRect` and `ClipToRects` with rectangles, `ClipToMask` with an image
    used as coverage. A clip only shrinks until the state is restored; `CGContextResetClip`
    sets it back to the whole context. (D1)
67. `CGContextGetClipBoundingBox` returns a box of the clip in user space. (D1)
68. Pending-probe `coregraphics/clip`: whether clip edges are anti-aliased (`rect`, `path`);
    how two clips in one pixel combine (`product`); the box's rounding (`box`); an empty clip
    (`empty`); the sense of a mask and of an image used as one (`mask`).

## Compositing

69. A painted colour `S` with alpha `Sa` is combined with the pixel `D`, `Da` under the blend
    mode. D1 gives, for premultiplied values: normal `R = S + D (1 - Sa)`; clear `R = 0`; copy
    `R = S`; source in `R = S Da`; source out `R = S (1 - Da)`; source atop
    `R = S Da + D (1 - Sa)`; destination over `R = S (1 - Da) + D`; destination in
    `R = D Sa`; destination out `R = D (1 - Sa)`; destination atop `R = S (1 - Da) + D Sa`;
    XOR `R = S (1 - Da) + D (1 - Sa)`; plus lighter `R = min(1, S + D)`. For plus darker D1
    prints `R = MAX(0, (1 - D) + (1 - S))`, which as written is never below 0; what it stores
    is pending-probe `coregraphics/blend:mode`.
70. Multiply, screen, overlay, darken, lighten, colour dodge, colour burn, soft light, hard
    light, difference, exclusion, hue, saturation, colour and luminosity are the PDF blend
    modes. (D1, S1 11.3.5)
71. Pending-probe `coregraphics/blend`: the 8-bit arithmetic of source-over, value by value
    (`over-gray`, `over-rgba`, `over-table`); each mode's stored results (`mode`,
    `mode-gray`); whether values are blended as encoded or as linear light (`space`); 16-bit
    and float results (`deep`); the order of the products of coverage, colour alpha and
    context alpha (`global-alpha`, `cover-alpha`); coverage with modes that are not
    source-over (`copy-clear`).

## Images

72. `CGImageCreate` describes pixels that a data provider supplies: width, height, bits a
    component and a pixel, bytes a row, colour space, bitmap info, an optional decode array,
    whether to interpolate, and a rendering intent. `CGImageMaskCreate` makes a mask: one
    component, painted with the fill colour, where a sample of 0 paints fully. (D1)
73. `CGContextDrawImage` scales the image into the given rectangle of user space. (D1) In a
    context whose y points up the image is upright. (D2)
74. `CGImageCreateWithImageInRect` returns the part inside the rectangle, after the rectangle
    is made integral and cut to the image; it is `NULL` when nothing is left. (D1)
75. Pending-probe `coregraphics/image`: which parameters `CGImageCreate` refuses (`create`);
    that a 1:1 draw stores the source bytes (`draw-exact`); conversion between bit depths and
    of alpha that is not premultiplied (`draw-exact`); decode arrays (`decode`); masks
    (`mask`); the filter of each interpolation quality, up and down (`scale-up`, `scale-down`,
    `subpixel`); the edge of a scaled image (`edge`); colour conversion of images
    (`colorspace`).

## Data providers and consumers

76. A provider is sequential (`getBytes`, `skipForward`, `rewind`, `releaseInfo`) or direct
    (`getBytePointer`, `releaseBytePointer`, `getBytesAtPosition`, `releaseInfo`), or wraps
    memory, a `CFData`, a file name or a URL. `CGDataProviderCopyData` returns all its bytes.
    A consumer has `putBytes` and `releaseConsumer`, or wraps a `CFMutableData` or a URL. (D1)
77. Pending-probe `coregraphics/data`: the order and sizes of the calls (`sequential`,
    `direct`), when release callbacks run (`with-data`), whether `CopyData` of a `CFData`
    provider returns the same object (`cfdata`), a missing file (`file`).

## Later phases

What the documentation states is enough to plan these; nothing about their results is
measured, and each gets its own section here, with its probes, in the change that starts the
phase.

- **Gradients and shadings** (D1, S1 8.7.4, 7.10): `CGGradient` with colour stops,
  `CGContextDrawLinearGradient`, `DrawRadialGradient`, conic gradients, `CGShading` with a
  `CGFunction`, extension before the start and after the end. Not measured: the space the
  colours are interpolated in, the number of steps, pixel values. Planned probe: R319
  `coregraphics/gradient`.
- **Patterns** (D1, S1 8.7.3): coloured and stencil patterns, tiling modes, pattern phase in
  device space. Planned: R320 `coregraphics/pattern`.
- **Transparency layers, shadows, layers** (D1, D2): a transparency layer is painted as one
  object with the state's alpha, blend mode and shadow; a shadow's offset is in base space
  and is not changed by the matrix. Not measured: what blur a given radius is. Planned: R321
  `coregraphics/layer`.
- **Fonts and glyphs** (D1, S7): `CGFont` reads font data; the context draws glyphs at
  positions. Planned: R322 `coregraphics/font`, with an openly licensed font file.
- **PDF** (D1, S1): `CGPDFDocument` reads, `CGPDFContext` writes. Planned: R323
  `coregraphics/pdf-read`, R324 `coregraphics/pdf-write`.
- **PNG and JPEG providers** (D1, S8). Planned: R325 `coregraphics/image-file`.
- **Path set operations** (D1). Planned: R326 `coregraphics/path-set`.
- **Displays, windows, events** (D1): the claims of `Docs/spec/windowserver.md` (R18 to R25,
  R90 to R94) already cover much of what the window server does. Planned: R327
  `coregraphics/display`, R328 `coregraphics/event`.
- R329 is kept free.

## Tests

- Every probe of the group becomes a test: the same program is built against GRAPHYX's
  headers, run on GRAPHYX, and its lines are compared with the results file. Lines that the
  design declares ours (for instance the bytes of an ICC profile) are left out by name.
- Until a results file exists, the host suites check the values that follow from the
  standards above and from the documented rules (design, "Tests").

## Open points

Everything marked pending-probe above; in the order in which it blocks work:

1. `coregraphics/types` and `coregraphics/library` before PR 1 merges its headers: enum
   values, layouts, constants, the header set, where the base types live.
2. `coregraphics/fill`, `blend`, `clip`, `stroke` and `color` decide whether the rasteriser's
   and the compositor's rules (design) are macOS's. They are built so that a rule can change
   without a change of structure (ADR-894, ADR-895).
3. `coregraphics/speed` gives the numbers that GRAPHYX has to beat on the same Mac (design,
   "Performance").
4. All of it again on 26.5 itself, and on an Intel Mac: the owner's Macs run 26.3 on arm64,
   where x86_64 results come from Rosetta and settle no x86_64 claim.
