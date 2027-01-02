<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreGraphics

How GRAPHYX builds `CoreGraphics.framework` (S22 to S25, GAP-28). What macOS does is in
[the spec](../spec/CoreGraphics.md), cited here as "claim n"; the decisions are ADR-890 to
ADR-906. Phase 1 is built. A rule marked **ours** is one that the
documentation leaves open and no probe has measured; it is what the code does until a
results file says otherwise.

## What exists today

| Part | State |
|---|---|
| `Frameworks/CoreGraphics` | phase 1: the public headers of phases 1 to 9, the engine and `api/`. The four files of the C prototype that were here are in `Docs/design/archive/c-prototype/` (ADR-890) |
| `CoreGraphics/private/CGRasterPrivate.h` | the rasteriser for QuartzCore (ADR-906) |
| `Tests/host/corefoundation` | the stand-in for the Core Foundation runtime, for the host tests of every framework (ADR-893) |
| `CoreFoundation/CFCGTypes.h` | `CGFloat`, `CGPoint`, `CGSize`, `CGRect` (ADR-328) |
| SkyLight | the window server and its client half, in memory formats of 32 bits a pixel, `0xAARRGGBB` in a little-endian word, premultiplied (`ws_composite.h`) |
| Probes | `Tests/probes/coregraphics`, R300 to R312 and R318, not yet run |

## Goals

1. A program built for macOS 26.5 finds every name it imports from CoreGraphics, with Apple's
   types and layouts (claims 8 to 16).
2. Drawing gives the pixels macOS gives wherever a probe measured them, and the values of the
   public standards elsewhere.
3. The same input gives the same bytes on arm64 and x86_64, with and without SIMD (ADR-899).
4. No input ends the process or reads or writes outside its buffers: every file format is
   parsed as untrusted bytes, with limits, and fuzzed (ADR-901).
5. Each drawing operation has a benchmark; on the same Mac the engine is at least as fast
   as macOS's own on the scenes of `coregraphics/speed`, and CI fails when a number gets
   worse (ADR-902).

## Layers

```
 AppKit, QuartzCore, CoreText, programs
   |  public names: CG...                          private names, by agreement (ADR-903, 905)
 CoreGraphics.framework
   api/          the objects and the exported functions        Core Foundation objects
   ------------------------------------------------------------------------------------
   path/   raster/   paint/   blend/   color/   image/   font/   pdf/      plain C engine
   ------------------------------------------------------------------------------------
   window/       CGDisplay..., CGWindow..., CGEvent...   --->   SkyLight (client half)
   |
 CoreFoundation, libSystem (libm, libdispatch, libz through ImageIO only)
```

- **CoreGraphics proper** is Quartz 2D: everything a program can do without a window server.
  It links CoreFoundation and libSystem and nothing else.
- **The window side** (`CGDirectDisplay.h`, `CGWindow.h`, `CGEvent.h` and their relatives) is
  a thin part of CoreGraphics that calls SkyLight's client half. SkyLight never calls
  CoreGraphics: it needs only the geometry types, which are CoreFoundation's. So the link goes
  one way, CoreGraphics to SkyLight, and the window server does not load a rasteriser
  (ADR-891). If `coregraphics/library:owner` shows that macOS keeps those functions in
  SkyLight and CoreGraphics passes them on, we do the same with the same names; the split of
  the source does not change.
- **ImageIO** is its own framework, `Frameworks/ImageIO`, built by this work package in phase
  6 (ADR-904). It holds the decoders and encoders (PNG on `Libraries/zlib`, JPEG, then GIF,
  TIFF and the rest), `CGImageSource` and `CGImageDestination`. CoreGraphics's two file
  functions, `CGImageCreateWithPNGDataProvider` and `...JPEGDataProvider`, call it through an
  upward link, as CoreFoundation calls Foundation (ADR-327).
- **Colour management** is a module of CoreGraphics (`color/`) that knows nothing of
  CoreGraphics's objects, so that it can become `ColorSync.framework` unchanged when a
  program needs that library (ADR-898). No program of the census imports ColorSync today.
- **Fonts.** One parser of font data lies below both frameworks: `libFontParser` in
  `PrivateFrameworks/FontServices`, built by the CoreText work. CoreGraphics owns `CGFont` on
  top of it, the glyph's pixels and the glyph cache; CoreText owns lookup, shaping and layout
  and draws through public CoreGraphics functions (ADR-903).
- **QuartzCore** composites layers; it draws their contents through a `CGContext` and reads
  them as bitmaps or display lists (ADR-905, proposed).

## Source tree

```
Frameworks/CoreGraphics/
  include/CoreGraphics/      the public headers, one for each of Apple's (claim "Headers")
  include/CoreGraphics/private/   names for CoreText, QuartzCore and AppKit only (ADR-903, 905)
  src/
    api/        CGColor.c, CGPath.c, CGContext.c, ...: one file for each public header
    base/       object glue, once, checked arithmetic, arenas, logging
    geometry/   rectangles and transforms
    path/       storage, builders, flattening, bounds, hit test, stroker, dasher, set operations
    raster/     edges, coverage, spans, clip
    paint/      what a span is filled with: colour, gradient, image, pattern
    blend/      span blenders and stores; blend/arm64 and blend/x86_64 for SIMD
    color/      spaces, transfer functions, matrices, ICC, conversions
    image/      pixel formats, unpacking, scaling filters
    font/       phase 7: CGFont's side of libFontParser, glyph cache
    pdf/        phase 8
    window/     phase 11
Manifests/CoreGraphics/manifest.toml
Tests/host/coregraphics_<module>/     one suite for each engine module and one for the API
Tests/userland/CoreGraphics/          the built framework: identity, links, exports
Tests/images/userland/coregraphics.c  the program that runs on GRAPHYX
Tests/probes/coregraphics/            what macOS does
```

Names follow ADR-161: Apple's public names where programs look them up, plain names inside
(`path_flatten`, `raster_fill`, `blend_over_8888`), no project prefix.

## Two strata

The engine (everything under `src` except `api/` and `window/`) is C11 with `<math.h>` and no
other dependency: no CoreFoundation, no system header. It takes plain structs and returns
plain structs. So it builds and runs on any host under the address and undefined-behaviour
sanitizers, is fuzzed there, and is benchmarked there, on Linux in CI and on the owner's Mac
beside macOS's own CoreGraphics (ADR-893).

`api/` makes the engine's structs into Core Foundation objects and is the only place that
knows `CFRuntimeClass`, `CFData`, `CFString`, `CFURL` and the collections. It is built for the
two GRAPHYX targets by forge. For the host, a small stand-in for the Core Foundation runtime
(`Tests/host/corefoundation`: retain counts, type registration, strings, data, numbers, arrays,
dictionaries, URLs, on the tree's own Core Foundation headers) lets the whole public interface
of phases 1 to 5 run under sanitizers too. It is test equipment, never shipped. It is stricter
than the real runtime: a wrong release, type or index ends the test. Each of its source files
begins with what differs. CoreText, QuartzCore and AppKit use the same one.

## Objects

Each type of claim 13 is registered once with `_CFRuntimeRegisterClass`, on first use, and
made with `_CFRuntimeCreateInstance`. The class supplies `finalize`, `equal`, `hash` and
`copyDebugDesc`; their results follow the probe (`coregraphics/types`).

| Object | Holds | Mutable |
|---|---|---|
| `CGColorSpace` | a `color_space` of the engine; named ones are made once and kept | no |
| `CGColor` | a retained space, components and alpha inline, or a pattern | no |
| `CGPath` | a `path`: element types, points, cached boxes | `CGMutablePath` only; every copy is a new object (`path:copy`) |
| `CGDataProvider`, `CGDataConsumer` | callbacks and info, or the wrapped object | no |
| `CGImage` | the description of claim 72, a retained provider and space, and a decoded-pixels cache that can be dropped | no |
| `CGContext` | the state stack, the current path, and a table of functions of its kind: bitmap, layer, PDF, display list, window | yes, one thread |
| `CGGradient`, `CGShading`, `CGFunction`, `CGPattern`, `CGLayer`, `CGFont`, PDF types | later phases | |

A context's kind is a table (`struct context_ops`: draw path, draw image, draw glyphs, draw
shading, begin and end layer, begin and end page, flush). The front end in `api/CGContext.c`
keeps the state and the path and calls the table; the bitmap kind is the rasteriser, the PDF
kind writes operators, the display-list kind records. So every kind gets the same state
semantics (claims 55 to 60) from one piece of code.

A bitmap context's pixels are a counted buffer. `CGBitmapContextCreateImage` shares it with
the image and marks it shared; the next drawing call copies it first if the image still lives.
That is claim 54 without copying when the image is released before the next draw, which is
the common pattern.

## Paths

`path` keeps one byte an element and the points as doubles in one array, grown by doubling.
The box of the control points is kept up to date while the path is built; the tight box is
computed on first request, and an immutable path keeps it, with an atomic flag.

The points, their order and their number are macOS's wherever a probe measured them; each rule
stands with its line in the code.

- **Builders.** An arc is whole quarters and then the rest, with control distance
  `4/3 tan(sweep/4)` times the radius; for a quarter it is 0.5522847498. A rectangle starts at its
  minimum corner and runs to maximum x first; an ellipse starts at its maximum x; a rounded
  rectangle starts in the middle of its side of maximum x. A move replaces a move before it.
- **Flattening for drawing** halves a cubic until no coordinate of its control points' second
  differences is above 0.0625 device pixel, or the state's flatness if that is larger. Its
  depth is at most 10, without recursion or allocation: lines go straight to whoever asked.
  A part whose control points are all beyond 2^20 pixels on one side is one line: no clip box
  reaches there, and the rule does not depend on the clip.
  **Flattening for a copy** is another rule: equal steps of the parameter, the least power of
  two that Wang's bound asks for.
- **Tight box** from the roots of each curve's derivative. **Hit test** by the winding number
  of a ray to the right, curves halved until they are decided; a point on an edge is inside.
- **Stroker.** Works in user space and sends its outline through the matrix. For each subpath
  it sends the left side forwards and keeps the right side, which it sends backwards at the
  end: one closed outline, or two for a closed subpath. Each side of a curve is one cubic, with
  its handles changed by what an arc of half the width over the same turn needs; the curve is
  halved first where that is more than 1/16 of half the width off (**ours**: the rule by which
  macOS halves is not known, and loops and cusps differ for it). Joins lead from one side to
  the next without passing through the corner, as macOS's do, so the outline may overlap
  itself: the rasteriser resolves that (ADR-894). `CGPathCreateCopyByStrokingPath` records the
  same outline (ADR-897).
- **Dasher.** Cuts subpaths by length in user space into open subpaths. Curves stay curves;
  their length is that of lines at most half a unit away. The first and the last dash of a
  closed subpath are not joined.
- **Set operations** (phase 10): all curves flattened to the tolerance the caller's threshold
  implies, a sweep over the segments with exact predicates, output as lines. Designed in that
  phase.

## Rasteriser

It turns a path in device space and a fill rule into spans of coverage (ADR-894). What it gives
is macOS's rule (`fill:sweep-*`, `diagonal`, `rule`, `aliased`): the area of the pixel that is
inside under the fill rule, in 256ths, rounded down, and 255 for a full pixel.

1. **Edges.** Lines are put on a grid of 1/16384 pixel. Those above, below and right of the clip
   are dropped; those to its left are kept as they are, so that the clip changes no byte. A
   subpath with a point that is not finite is empty; what lies beyond ±2^22 pixels is cut in
   doubles first. Each edge gets the number of its chain: a part of the path that runs one way.
2. **Coverage.** Each edge piece adds the signed area to its right to the cell that it passes and
   to the next one, in integers: no drift, and the same result on every machine. A bit for each
   group of four cells says which were touched. The running sum along the row is the winding
   number and the area together.
3. **Crossings.** Where all edges in a cell belong to one chain, or to one convex loop, only two
   neighbouring winding numbers occur in it, and the sum gives the area directly. Most cells of
   most shapes are like that, and a shape that is one convex loop takes a loop of its own, 16 rows
   at a time. Every other cell is resolved from the edges inside it alone: where they cross, and
   which part is inside. Both ways give the same bytes where both apply; the suite draws shapes
   twice to prove it.
4. **Limits.** A cell with more than 32 edges, and every conflict in a row that more than 2048
   edges of the shape pass, is sampled at 16 by 32 points. Edges right of the clip are counted
   for their rows, so that too depends on the shape and the row alone, and never on the clip. The limit of a
   cell is where resolving it, which grows with the square of its edges, costs about what
   sampling does: with 48 or 64 in place of 32 the dashed curves of the benchmark take 5 to 10 ms
   more, for 3 of 255 in a few hundred pixels. The limit of a row is for shapes that no cell limit
   holds, many edges in each of many pixels; the scenes of the benchmark have at most 1447 edges in
   a row, so no ordinary drawing comes near it.
5. **Spans.** A run of untouched cells with full coverage is one solid span; with none, it is
   skipped; touched cells become a mask span with a byte a pixel. The compositor gets
   `(y, x, length, coverage or mask)`.

Without anti-aliasing a pixel is painted when any area of it is inside.

A rectangle along the axes that is alone in its shape does not go through edges, and has another
rule on macOS: its sides go to the nearest 1/256 pixel and the byte is the area in 255ths,
rounded down.

### Thin strokes

A stroke at most one pixel wide, which most lines of an interface are, goes another way
(`src/raster/thin.c`): each line is a parallelogram one pixel wide, evaluated a column or a row at
a time, without the stroker. That is macOS's own rule as far as it is measured (claim 65 of the
spec), and it says too how lines go over each other, so one buffer of bytes is enough. Sixteen pieces are computed together in loops that the compiler vectorises. Each line is cut
once for a band of 64 rows, whose buffer has a margin that takes what a line writes beyond it, so
no single pixel needs a bounds test.

### Clip

A clip is a box and, when it is more than a box on pixel edges, a list of rows, each a list
of runs `(length, coverage)`; equal rows following each other are stored once (ADR-896). It
is never changed once made, so saving a state is a retain. Intersecting with a path walks the
rasteriser's spans and the clip's runs together and multiplies. Rectangles cut each other in
doubles before any coverage is made, and so does a rectangle that is filled (`clip:product`). A
rounded rectangle of any size costs a few runs for each corner row and one row for the
middle. Filling through a clip walks the same two lists; a run of full clip coverage costs
nothing for each pixel.

## Compositing

Pixels are premultiplied inside, and blending is done on the encoded values of the context's
colour space (`blend:space`). A drawing call becomes, for each span:

```
 source            solid colour | gradient | image sampler | pattern | layer
 x coverage        span's value or mask, times the clip's run, times the state's alpha
 blend             one of 28 modes (claims 69, 70)
 store             the context's pixel format
```

- **Work formats.** 8-bit contexts (grey, alpha, RGB with any alpha position and byte order)
  are blended in 8 bits, four channels at once, in the destination's own byte order: nothing
  is unpacked. 16-bit and float contexts, and the PDF modes that are not separable, run in
  32-bit float, premultiplied, a block of at most 256 pixels at a time in a buffer on the
  stack: load, blend, store.
- **Arithmetic in 8 bits** is macOS's (`blend:over-gray`, `over-rgba`, `over-table`,
  `cover-alpha`, `copy-clear`, `fill:alpha`): each byte is one sum `s k + d (255 - a k)`, divided
  by 255 once, with `k` the coverage. Only the rounding differs: to the nearest where the colour
  is translucent, down where it is opaque or copied, and in one-byte formats the source's part
  up and the destination's down. `src/blend/blend.h` has the formulas. Every sum fits 16 bits, so
  the division is an addition and a shift. A colour becomes bytes by
  `round(component * alpha * 255)`.
- **Kernels.** The combinations that programs use all the time have their own loops: solid
  colour over, solid colour copy, mask over, image over and image copy at 1:1, each for 8888
  and for 8-bit single channel. Everything else goes through the general path of three
  function pointers a span (fetch, blend, store), never a call a pixel.
- **SIMD.** Each kernel has a scalar form, which is the definition, a NEON form for arm64 and
  an SSE2 form for x86_64, with an AVX2 form chosen once at start by `cpuid`. A SIMD form
  must give the scalar form's bytes for every input; the suite proves it exhaustively for
  single-channel kernels and on random and boundary inputs for the rest (ADR-895).

## Colour

A `color_space` is a model, a component count, and a way to and from the profile connection
space, CIE XYZ at D50 (S2): three transfer functions (the seven-parameter curve of S2, or a
table) and a 3 by 3 matrix, adapted from the space's white with the Bradford matrix. The
numbers of each named space of claim 43 come from S3, S4, S5 and S9, not from a profile file.

- **One colour** (`CGColorCreateCopyByMatchingToColorSpace`, a fill colour): in doubles:
  decode, matrix to XYZ, matrix from XYZ (the two multiplied once and kept), encode. Spaces
  that are not "extended" clamp to 0 to 1 at the end; extended ones use the mirrored curve
  for negative values. Grey to RGB sets the three components from the grey's luminance; RGB
  to grey is the Y of XYZ, encoded with the grey's curve.
- **Pixels.** A conversion between two spaces is made once and kept in a small table by
  (source, destination, intent). For 8-bit RGB: a table of 256 linear values for each source
  channel, the matrix in 32-bit float in a fixed order with contraction off, and an encode
  table of 4096 entries indexed by the rounded linear value; each table entry is the
  correctly rounded value of the double formula. Grey to grey is one table of 256. The same
  space on both sides, by identity or by equal numbers, is no conversion at all.
- **Device spaces** are treated as sRGB and as grey with the curve of sRGB, which is also what
  the space named for gamma 2.2 has (`color:match`, `color:ramp`). Device CMYK converts by S1 10.3 (`r = 1 - min(1, c + k)`) until phase 6.
- **ICC** (phase 6): a reader for version 2 and 4 profiles (matrix and curves, `lut8`,
  `lut16`, `lutAtoB`, `lutBtoA`), bounded and fuzzed; a writer that makes the profile of a
  named space for `CGColorSpaceCopyICCData`. Rendering intents select the profile's table;
  for matrix profiles all four are the same conversion.

Against macOS 26.3 every colour drawn into 8 bits has the same bytes (`color:draw8`, `blend:space`) but one:
white of half alpha over black in Display P3, where macOS's red is 1 less. Converted
components, which are floats, differ by less than 1e-6 (`color:match`, `color:ramp`).
`image:colorspace` waits for image drawing.

## Images

An image keeps its provider. To draw, the bitmap kind asks `image/` for rows in the work
format: a fetcher made for the image's description (bits, alpha, byte order, decode, index)
unpacks, premultiplies and converts colour, into a cache kept with the image and dropped
under memory pressure. A direct provider's memory is read in place when the description is
already the work format and no conversion is needed: drawing a window-sized image at 1:1 is
then one blend kernel over the provider's bytes.

Sampling (phase 5): none is nearest; low is bilinear; medium and high add a box reduction
first when the image shrinks by more than two, and high uses a separable cubic. These are
placeholders in the strict sense: `image:scale-up` and `scale-down` print macOS's response to
a single bright pixel for each quality, which is the filter itself, and the filters are
written from that.

## Performance

The rules (ADR-902):

- **Nothing is allocated while a span is drawn.** A context owns an arena for edges, cells
  and span buffers; it grows to the largest need seen and is reused. Flattening and stroking
  stream into the rasteriser.
- **Work follows the shape, not its box.** Bands of 16 rows keep the working memory
  small; the touched bits skip empty space; solid runs skip the mask.
- **The common case is one loop.** Rectangle on pixel edges, opaque colour, box clip: a fill
  of rows with no rasteriser and no blend.
- **Caches** where the same work returns: conversions, gradient tables, decoded images,
  scaled images, glyphs. Each has a size limit and a test that it is dropped.
- **Several cores** for operations above a pixel count that the benchmark sets: bands are
  independent, so `dispatch_apply` over them gives the same bytes as one thread. Not before
  phase 5, and only where the numbers show a gain.

The numbers:

| Suite | Measures | Compared with |
|---|---|---|
| `Tests/host/coregraphics_bench` | the scenes of `coregraphics/speed`, the same code, the same checksums, on the engine | `coregraphics/speed` on the same Mac: the engine builds with Apple's clang there |
| the same, in CI on Linux | ns a pixel, ns an edge for each kernel and scene | the accepted commit before it (`Tools/ci/bench-compare.sh`): a slowdown beyond noise fails |
| inside each suite | SIMD against scalar, a solid fill against `memset`, a 1:1 copy against `memcpy` | ratios, which do not depend on the machine |

No speed is claimed in this document. The first numbers come with PR 1 and are written into
STATUS.md with the machine they were measured on.

## Tests

- **Engine suites** (`Tests/host/coregraphics_path`, `_raster`, `_blend`, `_color`): expected values from the documentation's rules and from the standards
  (a transfer function's value from S3's formula, a blend from S1's), never from the code
  under test.
- **Against macOS** (`Tests/host/coregraphics_measured`): the Mac probes built with our sources,
  and every line compared with what the Mac printed on the same kind of processor, byte for byte. `differences.txt` names each
  line that differs, with its bound and the reason; a difference that grows, and one that is gone,
  fail the suite.
- **Reference comparison.** `Tests/host/coregraphics_raster` holds a second rasteriser that
  is slow and obviously right: for each pixel it clips the polygon to the pixel's square and
  takes the area, in doubles, and for overlapping edges it counts winding on a 64 by 64 grid.
  Random paths, rectangles at every 1/256 position, circles and stars must agree with it to
  the last bit where that reference is exact and within 1/255 elsewhere. The blend suite does the
  same against the formulas in doubles.
- **Headers** (`Tests/host/coregraphics_headers`): each header alone and all together as C, C++ and
  Objective-C, layouts, and the declared names against the list of exports.
- **API suite** (`Tests/host/coregraphics_api`): the program of the boot image against the claims
  of the spec, wrong calls, threads and a fuzzer, on the host with the stand-in.
- **Fuzzers** in the suites of every module that reads bytes or takes geometry from outside:
  path building from random calls, the rasteriser with random and extreme coordinates, ICC,
  and in their phases fonts, PDF and the image files. Those that read a file format
  get a seed corpus under `Tests/fixtures/coregraphics` with their phase.
- **The built framework** (`Tests/userland/CoreGraphics`): install name, versions, links,
  that every import is satisfied, and that the exports are exactly the list of
  `Docs/spec/CoreGraphics-exports.md` for the phase.
- **On GRAPHYX** (`Tests/images/userland/coregraphics.c`): the objects through real
  CoreFoundation, a drawing whose checksum the host suite fixed, and the functions the
  stand-in cannot run.
- **Probes as tests**: the spec's "Tests".

## Phases

Each phase is one pull request on `wp/coregraphics`, merged before the next begins.

| Phase | Contains | Needs probes |
|---|---|---|
| 0 | spec, this design, ADR-890 to 905, probes R300 to R312 and R318 | |
| 1 | all public headers of phases 1 to 9; geometry and transforms; `CGColorSpace` and `CGColor` for the spaces of claim 43 and the device spaces; `CGPath` with builders, boxes, hit test, flattening, stroked and dashed copies; `CGDataProvider`, `CGDataConsumer`; `CGImage` as an object; `CGBitmapContext` for 8-bit grey, alpha and RGB; state stack, clip, fills and strokes with dashes, source-over, copy and clear; the framework built by forge for both targets; the prototype archived; suites, fuzzers, first benchmark, boot program | R300 to R310, R312 |
| 2 | `CGGradient`, `CGShading`, `CGFunction`, linear, radial and conic drawing | R319 |
| 3 | `CGPattern`, pattern colour spaces, tiling | R320 |
| 4 | all 28 blend modes, transparency layers, shadows, `CGLayer` | R308, R321 |
| 5 | image drawing with every interpolation quality, masks, `ClipToMask`, tiled images, 16-bit and float contexts, bands on several cores | R311 |
| 6 | ICC reader and writer, the remaining colour spaces, `CGColorConversionInfo`, tone mapping; `Frameworks/ImageIO` with PNG and JPEG and CoreGraphics's two file functions | R325 |
| 7 | `CGFont` on `libFontParser`: metrics, names, tables, variations; glyph drawing, glyph cache; `CGFontPrivate.h` for CoreText. It needs only fills, so it moves to directly after phase 1 as soon as the parser is in `main` | R322 |
| 8 | `CGPDFDocument` and its object types, scanner and operator tables, `CGContextDrawPDFPage`; `CGPDFContext`; `CGPSConverter` | R323, R324 |
| 9 | display lists: a context that records, and replay; the private header for QuartzCore | |
| 10 | path set operations | R326 |
| 11 | displays, windows, events on SkyLight | R327, R328 |
| 12 | the Swift overlay's names, when the tree can build Swift libraries | R300 |

Phases 2 to 5 follow the order the work was given in. AppKit can draw rectangles, paths and
strokes from phase 1; it needs images (5) and glyphs (7) before a window looks like one, so
those two may move forward if the AppKit session asks.

## Phase 2: gradients and shadings

One pull request: the 23 functions that `Docs/spec/CoreGraphics-exports.md` has for phase 2. What
macOS does is decided by the lines of `coregraphics/gradient` (R319) and by nothing else; each such
point is one function or one constant.

```
 CGGradient ─┐   ramp: place -> colour     place: pixel -> t          blend: row of pixels
 CGShading  ─┴─> in the context's space -> linear, radial, conic ->   x clip x alpha -> memory
 (CGFunction)    src/paint/ramp.c          src/paint/place.c          src/blend
```

- **Objects** (`src/api/CGGradient.c`, `CGShading.c`, `CGFunction.c`). None changes after it is made.
  A gradient keeps its space, its stops in order, and its headroom. A function keeps the callbacks,
  and calls `releaseInfo` once, when the last reference goes. Which wrong arguments give NULL: R319
  `stops`, `function`, `wrong`.
- **Ramp.** From a place between 0 and 1 to a colour of the surface. Made for one drawing call, and
  complete before the first pixel is painted, because a `CGFunction` is the program's code and may
  draw into the same context. It is a table as long as the gradient is in pixels (spec, "Gradients
  and shadings"), mixed in the gradient's space, with the alpha not multiplied in. The object keeps its
  longest table in a `ramp_store`; no lock is held while a function runs, and a table that
  another thread replaces lives until its last user is done. The colours converted for the
  surface have 16 bits a channel and live for one call.
- **Dithering** (`src/paint/dither.c`, ADR-907). The bytes are made row by row with 16 thresholds.
- **Place.** For each row the clip's spans are walked, and the place of each pixel's middle is
  computed through the inverse of the matrix, in doubles. A matrix without an inverse paints
  nothing.
  - Linear: a sum that is linear in x; for each pixel it is computed from x and never by adding up,
    so that a clip or a band does not change a byte.
  - Radial: the circles of S1 8.7.4.5.4. The place is the larger root of the quadratic whose radius
    is not negative and that is inside the ends or extended; no such root is no colour.
  - Conic: the angle around the centre as a part of a turn.
- **Compositing.** `src/blend` gets a second kind of source, a row of premultiplied pixels, for
  normal, copy and clear, with coverage and the state's alpha. Phase 4's layers and phase 5's images
  need the same kernel. Scalar first, which is the definition, then SSE2, AVX2 and NEON with the same
  bytes (ADR-895).
- **Front end.** `context_ops` gets one entry, `paint_shading`, that takes the place and
  what gives a colour for a place.
  The current path stays as it is. The painted region is the clip; edges inside it are not smoothed.
- **Untrusted input.** Places, components, points and radii can be anything, also not finite. The
  memory of a ramp does not depend on them, and the time of a call is bounded by the pixels of the
  clip and the number of stops. The fuzzer of the API suite gets the new calls.

**Speed.** The Mac takes 2.0 ms for the linear and 2.2 ms for the radial gradient of
`coregraphics/speed`. Scenes without overlaps take 1.1 to 1.35 times the Mac's time on the machine
that the benchmark has run on, so the targets there are 2.7 ms and 3.0 ms. That is no claim against
the Mac.

**Tests.** `Tests/host/coregraphics_paint`: places against a slow reference in `long double`, ramps
against the formula, every clip box against the whole. `coregraphics_blend`: the new source, SIMD
against scalar. `coregraphics_measured` gets the probe `gradient`, `coregraphics_bench` its two
scenes, and the boot program a small picture with its checksum.

**State.** All of it is written and follows the lines of R319. Places for 1024 by 1024 pixels take
0.4 ms along a line, 0.9 ms in rings, 4.3 ms between two circles apart and 3.5 ms around a point (Xeon
at 2.3 GHz, AVX2, clang 18). Their loops have no branches and no fused operations, so the compiler's
vectors give the scalar bytes; x86_64 has a second copy of them for AVX2, and of the loops that take
the colours and dither. The angle is a polynomial of our own,
because the C library's `atan2` has other last digits on other systems. The Mac's times for the last
two are not measured. The drawn scenes take 2.1 ms (linear) and 2.6 ms (radial) on that machine, both
inside the targets.

## Phase 3: patterns

One pull request: the 10 names of phase 3. The rules that wait for the lines of
`coregraphics/pattern` (R320) are listed in `Docs/spec/CoreGraphics.md`; all that concern places are
in `src/paint/tiling.c`.

- **Objects** (`src/api/CGPattern.c`). `CGPattern` keeps its bounds, matrix, steps, tiling, whether
  it is coloured, and the callbacks; `releaseInfo` is called once. A pattern colour space keeps its
  base space, NULL for coloured patterns. A `CGColor` of such a space holds the pattern and the
  components of the base colour, and two are equal when both are.
- **State.** `struct paint` has a pattern, which it retains; the phase is in the state. The matrix of
  a pattern goes to the context's `pattern_space` and not to the user space of the moment (S1
  8.7.3.1), so that tiles of two shapes meet. In a cell that is the space of the cell.
- **Places** (`src/paint/tiling.c`). From the matrix, the bounds, the steps and the tiling: where the
  first cell lies, how far the others are from it, and which of them can touch a box. Cells along the
  rows and columns are whole pixels apart.
- **Pixels** (`src/api/tiles.c`, ADR-908). A bitmap context of our own, the canvas, has the
  destination's format with an alpha, or coverage alone for a stencil. It is made in one of three ways:

  | Cells | Canvas | Calls of the code |
  |---|---|---|
  | along the rows, the same distance apart | one step, which repeats | 1 |
  | along the rows, distances that differ | the box of the shape; a picture of the cell at each place | 1 |
  | turned, or much larger than the shape | the box of the shape | 1 for each cell in it |

- **Painting.** The colour of a stencil and the alpha go into the canvas once; then each span takes a
  row of pixels and gives it to `blend_row`, as a gradient does. Fills, strokes, rectangles and thin
  strokes get patterns that way, through `paint_shape` in `CGBitmapContext.c`.
- **The program's code** may draw into the context that is being painted. So the shape is measured
  first, the context gets other rasters while the code runs, and clip, alpha and blend mode are those
  of the call. After each cell the canvas's states are made new.
- **Untrusted input.** Nothing is painted for a step of 0, for numbers that are not finite or beyond
  10^12 pixels, and for a matrix without an inverse. A canvas never has more
  pixels than four times the shape's box and 65536. Steps below a pixel become one pixel, or of turned cells every n-th is drawn n
  times as large, and more than four cells for each pixel are refused. A pattern whose code
  paints with that pattern stops there, and patterns in cells of patterns stop at the eighth.
- **Speed.** A million pixels (`coregraphics/speed:pattern` and `pattern-turned`, cells of 16 by 16)
  take 1.0 ms with cells along the rows and 55 ms with turned ones, where the program's code runs 4000
  times, on the machine of the phase 2 numbers. macOS's times are not measured yet.

## Clipping to a mask

`CGContextClipToMask` is listed in phase 5, but its clip does not wait for image drawing.

- **Result.** The clip times the mask, as `clip_intersect_raster` does for a shape: a new `struct
  clip`, coverages multiplied to the nearest 1/255. An image mask gives `1 - sample` and a grey image
  the sample itself; an image with alpha gives its alpha, all measured on macOS 27 (claim 68).
- **Structure.** `clip_intersect_rows(clip, box, function, context)` in `src/raster/clip.c` asks
  `function` for the coverage of a row of the box, one row at a time, and makes the runs. It knows no
  images. The front end gives it a sampler that goes from the pixel's middle through the inverse of
  the matrix and the rectangle to the mask. Rows that are equal share their runs, as now.
- **Memory.** Runs suit shapes; a soft mask changes at every pixel and would need four bytes for
  each. A row whose runs need more room than its bytes is kept as bytes, and `clip_span` passes them
  on as a mask span, which the kernels already take.
- **Samples.** At 1:1 the samples are the coverage. How a mask is scaled is the sampler of phase 5,
  and its measured rules (R311) hold for both; until they are there `CGContextClipToMask` is not
  exported, because a wrong picture would be worse than a missing name.

## What the other sessions can rely on

From PR 1, for CoreText (`wp/coretext`), QuartzCore (`wp/quartzcore`) and AppKit (`wp/appkit`):

- `#include <CoreGraphics/CoreGraphics.h>` gives every public type and declaration of the
  headers table, with Apple's names, values and layouts. A declared function that is not yet
  exported fails at link time, never silently.
- `CGFloat`, `CGPoint`, `CGSize`, `CGRect` stay in `CoreFoundation/CFCGTypes.h`. `CGVector`,
  `CGRectEdge`, `CGAffineTransform` and `CGAffineTransformComponents` are defined in
  CoreGraphics's headers under a guard, and move to `CFCGTypes.h` by a CoreFoundation patch
  if `coregraphics/library:type-home` shows them there.
- A bitmap context in the window server's format is
  `CGBitmapContextCreate(data, w, h, 8, row, sRGB, kCGImageAlphaPremultipliedFirst |
  kCGBitmapByteOrder32Little)`: its memory is exactly a `ws_image`.
- Proposed private interfaces, to be agreed through the coordinating session before the
  phase that builds them:
  - for CoreText (phase 7, agreed in outline): `CoreGraphics/private/CGFontPrivate.h` with
    `CGFontCreateWithParserFace` and `CGFontGetParserFace`. Everything else CoreText uses is
    public: `CGContextSetFont`, `SetFontSize`, `SetTextMatrix`,
    `CGContextShowGlyphsAtPositions`, paths and images. Colour glyphs are composed by
    CoreText: layers as filled paths from phase 1, bitmaps as images from phases 5 and 6.
  - for QuartzCore (phase 9): a context that records into a display list, replay of a list
    into any context with a clip, and the list's bounds and opacity.
  - for AppKit: nothing private is planned; it uses the public interface.

## Risks

1. **The probes run late.** The headers' enum values and the coverage rules rest on them.
   Values stated by the documentation go in; the rest waits (ADR-310). Rules marked ours are
   single constants or single functions, each behind one name, so a result changes a line
   and its test.
2. **macOS may resolve overlapping edges exactly.** Then the coverage step gets the sampled
   path described above; the structure stays.
3. **Colour tables may differ from ColorSync's by one.** The spec will state the measured
   difference; matching a proprietary engine bit for bit on every input is not promised.
4. **The stand-in for Core Foundation can hide a difference from the real one.** Every object
   test also runs on GRAPHYX against the real one, in the boot program.
