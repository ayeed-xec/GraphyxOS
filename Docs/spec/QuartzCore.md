<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# QuartzCore 26.5

The parity target is macOS 26.5's `QuartzCore.framework` (Core Animation) on x86_64 and
arm64: the same public classes, functions, constants and behavior, so that a program's layers
look and move as on a Mac. This document is the census, the behavior as far as it is known,
the design, the performance plan and the phases. It is phase 0: it adds no framework code.
Why each choice was made is in ADR-960 to ADR-967.

Three words are used with one meaning each. **Measured**: a probe on a Mac printed it, and the
line is cited. **Documented**: Apple's public documentation or a public header says it.
**Not measured**: neither; the claim is marked `pending-probe` with the check that settles it,
and code written from it is a choice of ours until then.

## Sources

| Id | Source |
|---|---|
| D1 | Apple, "Core Animation Programming Guide" (developer.apple.com, documentation archive), with its appendices "Layer Style Property Animations", "Animatable Properties" and "Key-Value Coding Extensions" |
| D2 | Apple, Core Animation API reference, `developer.apple.com/documentation/quartzcore`, one page for each class, protocol, function and constant |
| D3 | Names, types and constant values of the public macOS 26.5 SDK headers of QuartzCore, as the reference pages of D2 give them. No header text is copied (ADR-310) |
| O1 | probes `Tests/probes/windowserver/*`, macOS 26.6.2 (25G83), Mac16,12, `Tests/probes/results/20261229T174502Z-Mac16,12-25G83-disk.txt`; a number after it is a line of that file |
| W1 | `Docs/spec/windowserver.md`; "claim n" is its claim n |
| S1 | W3C, "CSS Easing Functions Level 1": the cubic Bézier easing function with the input on the x axis |
| S2 | W3C, "CSS Transforms Module Level 2", sections on decomposing and interpolating a 4x4 matrix |
| S3 | D. Kochanek and R. Bartels, "Interpolating splines with local tension, continuity, and bias control", SIGGRAPH 1984 |
| S4 | The Chromium project's own source (BSD-3-Clause), `ui/base/cocoa/remote_layer_api.h`: which private QuartzCore names that program declares and uses. Read only for the names it imports |

O1 is from macOS 26.6.2 on one arm64 Mac, as all of W1. Every measured claim is therefore
still pending for 26.5 and for x86_64; the same checks settle it.

## Census

### What a program links

The install name is `/System/Library/Frameworks/QuartzCore.framework/Versions/A/QuartzCore`
(D3). QuartzCore links 28 libraries on the Mac studied (O1, the `link` lines; study row 1.7).
How many names it exports, and which image owns each class, is **not measured**: R350.

### Public classes

Phase is the phase of "Phases" below in which the class becomes usable. A class that is only
named there exists as a class with its documented properties, so that a program that looks it
up finds it, and says in this table what it does not do yet.

| Class | Superclass | Phase | Note |
|---|---|---|---|
| `CALayer` | `NSObject` | 1 model, 3 pixels | |
| `CAAnimation` | `NSObject` | 1 | |
| `CAPropertyAnimation` | `CAAnimation` | 1 | |
| `CABasicAnimation` | `CAPropertyAnimation` | 1 | |
| `CAKeyframeAnimation` | `CAPropertyAnimation` | 1 | |
| `CASpringAnimation` | `CABasicAnimation` | 1 | |
| `CAAnimationGroup` | `CAAnimation` | 1 | |
| `CATransition` | `CAAnimation` | 1 object, 5 pixels | `filter` is kept and not drawn: Core Image is not in scope |
| `CAMediaTimingFunction` | `NSObject` | 1 | |
| `CAValueFunction` | `NSObject` | 1 | |
| `CATransaction` | `NSObject` | 1 | |
| `CADisplayLink` | `NSObject` | 4 | |
| `CARenderer` | `NSObject` | 3 | draws a layer tree in the program itself; on macOS into a Metal texture, here into a bitmap until there is Metal |
| `CAShapeLayer` | `CALayer` | 5 | |
| `CAGradientLayer` | `CALayer` | 5 | axial, radial, conic |
| `CATextLayer` | `CALayer` | 5 | needs CoreText |
| `CAScrollLayer` | `CALayer` | 5 | |
| `CATransformLayer` | `CALayer` | 5 | |
| `CAReplicatorLayer` | `CALayer` | 5 | |
| `CATiledLayer` | `CALayer` | 5 | |
| `CAConstraint`, `CAConstraintLayoutManager` | `NSObject` | 5 | |
| `CAEmitterLayer`, `CAEmitterCell` | `CALayer`, `NSObject` | 7 | |
| `CARemoteLayerClient`, `CARemoteLayerServer` | `NSObject` | 6 | need the render server |
| `CAMetalLayer`, `CAMetalDisplayLink` | `CALayer`, `NSObject` | 7 | need Metal and a GPU driver; until then `nextDrawable` gives nil |
| `CAEDRMetadata` | `NSObject` | 7 | kept, not used: the first pixel format has 8 bits |
| `CAOpenGLLayer` | `CALayer` | not planned | deprecated by Apple; it needs OpenGL, which GRAPHYX does not plan. The class exists and draws nothing |

Protocols: `CAMediaTiming`, `CAAction`, `CALayerDelegate`, `CAAnimationDelegate`,
`CALayoutManager`, `CAMetalDrawable` (D2).

### Public functions and data

- `CACurrentMediaTime`.
- `CATransform3DIdentity` and `CATransform3DIsIdentity`, `EqualToTransform`,
  `MakeTranslation`, `MakeScale`, `MakeRotation`, `Translate`, `Scale`, `Rotate`, `Concat`,
  `Invert`, `MakeAffineTransform`, `IsAffine`, `GetAffineTransform`; the `NSValue` methods
  `valueWithCATransform3D:` and `CATransform3DValue`.
- `CAFrameRateRangeMake`, `CAFrameRateRangeIsEqualToRange`, `CAFrameRateRangeDefault`.
- The string constants: fill modes, timing function names, value function names, gravity,
  filters, corner curves, transition types and subtypes, keyframe calculation and rotation
  modes, `kCAOnOrderIn`, `kCAOnOrderOut`, `kCATransition`, the `kCATransaction...` keys, and
  those of the later layer classes. Their names are in D2. The value of each string is
  **not measured** where D2 does not print it: R350 prints every one.

### Private names that real programs import

Our AppKit is ours and uses only what this design gives it. Other programs that were seen to
use private names of QuartzCore:

| Program | Names | Source | Phase |
|---|---|---|---|
| Chromium and what is built on it | `CAContext` (`contextWithCGSConnection:options:`, `contextId`, `layer`), `CALayerHost` (`contextId`), `CGSConnectionID` | S4 | 6 |

A private name is added only when a program is seen to need it and what it does is known from
public sources or a probe, as for SkyLight (W1, design "SkyLight's exported functions"). The
census of one program goes under `Docs/spec/census`.

## Behavior

Each claim has its source. `pending-probe` names the check, as `quartzcore/<probe>:<check>`.

### Time

1. `CACurrentMediaTime()` is the host's absolute time in seconds: `mach_absolute_time`
   converted (D2).
2. Every layer and animation has `beginTime` 0, `duration` 0, `speed` 1, `timeOffset` 0,
   `repeatCount` 0, `repeatDuration` 0, `autoreverses` NO and `fillMode` removed (D2).
3. Time goes down a tree: from the parent's time `tp`, the local time is
   `t = (tp - beginTime) * speed + timeOffset` (D1, "Customizing the Timing of an
   Animation"; D2 `CAMediaTiming`).
4. An animation whose `duration` is 0 or negative takes the duration of the transaction it is added in,
   0.25 s unless set (D2). `pending-probe` `quartzcore/animation:default-duration`.
5. An animation whose `beginTime` is 0 begins at the layer's time at which its transaction
   commits (D1). What `animationForKey:` then reads back, and whether the time is that of the
   commit or of the first frame after it, is `pending-probe`
   `quartzcore/animation:begin-time`.
6. One run of an animation lasts `duration`; with `autoreverses` it is followed by the same
   run backwards. `repeatCount` repeats that unit, also by a fraction; `repeatDuration`
   instead gives the whole length. Setting both is undefined (D2).
7. Before its begin an animation shows its first value with fill mode backwards or both, and
   nothing otherwise. After its end it shows its last value with forwards or both. With
   `removedOnCompletion` YES, the default, it is then removed (D2).
8. How `timeOffset`, a `speed` of 0 and a negative `speed` act on an animation, and what a
   fraction in `repeatCount` shows with `autoreverses`, is `pending-probe`
   `quartzcore/animation:timing` (a paused layer makes each value exact, see "Probes").
9. A layer with `speed` 0 stands still at `timeOffset`; this is how programs pause and scrub
   (D1, "Pausing and Resuming Animations").

### Timing functions

10. A timing function is a cubic Bézier curve from (0,0) to (1,1) with two control points;
    the input is the x of the curve and the output its y (D2; S1 gives the mathematics).
11. The named functions have these control points (D2): linear (0,0) (1,1); ease-in (0.42,0)
    (1,1); ease-out (0,0) (0.58,1); ease-in-ease-out (0.42,0) (0.58,1); default (0.25,0.1)
    (0.25,1). `pending-probe` `quartzcore/values:timing-function` reads them back with
    `getControlPointAtIndex:values:`.
12. A `CAAnimation` without a timing function is linear (D2).
13. How exact Apple's solution of the curve is, and what control points outside 0 to 1 do, is
    `pending-probe` `quartzcore/animation:timing-function-values` (17 inputs for each named
    function, through a paused layer).

### Transforms

14. `CATransform3D` is sixteen `CGFloat`, `m11` to `m44`, by rows. A point is a row vector
    and is multiplied from the left: `p' = p * M`. A translation is in `m41`, `m42`, `m43`
    (D2, D3).
15. `CATransform3DConcat(a, b)` is `a * b`: `a` acts first. `Translate(t, ...)`,
    `Scale(t, ...)` and `Rotate(t, ...)` are the new matrix times `t` (D2).
16. `MakeRotation` with a vector of length 0 gives the identity; the page of `Rotate` calls
    the same case undefined, and ours leaves the matrix as it is. `Invert` of a matrix without
    an inverse gives the matrix itself (D2).
17. `IsAffine` is true when the matrix can be a `CGAffineTransform` exactly; then
    `GetAffineTransform` gives `a=m11 b=m12 c=m21 d=m22 tx=m41 ty=m42`; otherwise its result
    is undefined (D2).
18. The bits of each result (the order of the multiplications, what `MakeRotation` does with a
    vector that is not a unit, how small a determinant counts as none, what `IsIdentity`
    and `IsAffine` say to values a rounding away) are `pending-probe`
    `quartzcore/values:transform`, which prints every entry as a hexadecimal double.

### Layers

19. A layer's geometry is `bounds`, `position`, `anchorPoint` (unit), `anchorPointZ`,
    `zPosition`, `transform` and, for its sublayers, `sublayerTransform`. `frame` is derived:
    the bounds carried into the superlayer by the transform about the anchor point; setting it
    sets `position` and the size of `bounds` (D1, "Layer Geometry").
20. Default values (D2). `pending-probe` `quartzcore/values:default` prints every one:

    | Property | Default | Property | Default |
    |---|---|---|---|
    | `bounds`, `position` | zero | `anchorPoint` | (0.5, 0.5) |
    | `zPosition`, `anchorPointZ` | 0 | `transform`, `sublayerTransform` | identity |
    | `hidden` | NO | `doubleSided` | YES |
    | `geometryFlipped` | NO | `masksToBounds` | NO |
    | `opacity` | 1 | `opaque` | NO |
    | `contents` | nil | `contentsRect` | (0, 0, 1, 1) |
    | `contentsGravity` | `resize` | `contentsScale` | 1 |
    | `contentsCenter` | (0, 0, 1, 1) | `contentsFormat` | `RGBA8Uint` |
    | `minificationFilter`, `magnificationFilter` | `linear` | `minificationFilterBias` | 0 |
    | `backgroundColor` | nil | `cornerRadius` | 0 |
    | `maskedCorners` | all four | `cornerCurve` | `circular` |
    | `borderWidth` | 0 | `borderColor` | opaque black |
    | `shadowColor` | opaque black | `shadowOpacity` | 0 |
    | `shadowOffset` | (0, -3) | `shadowRadius` | 3 |
    | `shadowPath`, `mask` | nil | `edgeAntialiasingMask` | all four edges |
    | `shouldRasterize` | NO | `rasterizationScale` | 1 |
    | `needsDisplayOnBoundsChange` | NO | `drawsAsynchronously` | NO |
    | `allowsEdgeAntialiasing`, `allowsGroupOpacity` | NO, YES, unless the program's Info.plist says otherwise (`UIViewEdgeAntialiasing`, `UIViewGroupOpacity`) | `autoresizingMask` | 0 |
    | `filters`, `backgroundFilters`, `compositingFilter` | nil | `actions`, `style`, `name`, `delegate`, `layoutManager` | nil |

21. A layer is a container for any key: `setValue:forKey:` of an unknown key keeps the value,
    and a subclass may declare a `@dynamic` property, for which the accessors are made at
    run time. `+defaultValueForKey:` gives the value of a key never set (D1, "Key-Value
    Coding Extensions").
22. Key paths reach into structures (D1, the same appendix). `pending-probe`
    `quartzcore/values:key-path` reads and writes each:

    | Type | Fields |
    |---|---|
    | `CGPoint` | `x`, `y` |
    | `CGSize` | `width`, `height` |
    | `CGRect` | `origin`, `origin.x`, `origin.y`, `size`, `size.width`, `size.height` |
    | `CATransform3D` | `rotation.x`, `rotation.y`, `rotation.z`, `rotation` (the z), `scale.x`, `scale.y`, `scale.z`, `scale` (the mean of the three), `translation.x`, `translation.y`, `translation.z`, `translation` (a size: x and y) |

23. What a transform key path reads from a matrix that is rotated about two axes, sheared or
    mirrored, and what is left of the other parts after one is set, is `pending-probe`
    `quartzcore/values:key-path-transform`.
24. The model tree keeps what the program set. A layer reads back a new value at once, also
    while an animation shows another (O1 8948; claim 68). `presentationLayer` gives a copy with
    the values on screen now; `modelLayer` leads back (D2).
25. What `presentationLayer` gives for a layer that is in no window, before the first commit,
    and whether two calls in one turn give the same object, is `pending-probe`
    `quartzcore/animation:presentation`. The superlayer, sublayers and mask of a presentation
    layer are presentation layers too (D2).
26. Sublayers are drawn in the order of `zPosition`, and in array order where that is equal
    (D1). A plain layer flattens its sublayers into its own plane; only `CATransformLayer`
    keeps depth (D2).
27. `hitTest:` takes a point in the superlayer's coordinates and gives the farthest
    descendant that contains it, and nil for a point outside the layer's own bounds; `containsPoint:` takes one in the layer's own (D2). Whether
    hidden layers, layers of opacity 0, `zPosition`, `masksToBounds` and a mask count is
    `pending-probe` `quartzcore/values:hit-test`.

### Actions and implicit animation

28. When a property changes, when a layer enters or leaves a tree (`kCAOnOrderIn`,
    `kCAOnOrderOut`) and when sublayers are replaced (`kCATransition`), the layer asks
    `actionForKey:` and sends the answer `runActionForKey:object:arguments:`, unless the
    transaction has `disableActions` (D2).
29. `actionForKey:` searches in this order and stops at the first answer. `NSNull` becomes nil
    "before continuing" (D2); ours ends the search there with no action, and whether macOS
    does is part of `quartzcore/animation:implicit`: the delegate's `actionForLayer:forKey:`; the layer's
    `actions`; the `actions` dictionary in `style`; `+defaultActionForKey:`; the implicit
    action of Core Animation for that key, if it has one (D2).
30. The implicit action is an animation from the old value to the new, with the transaction's
    duration and timing function (D1). D1 (its table B-1) names a basic animation for
    `anchorPoint`, `backgroundColor`, `borderColor`, `borderWidth`, `bounds`, `contents`,
    `contentsRect`, `cornerRadius`, `filters`, `hidden`, `mask`, `masksToBounds`, `opacity`,
    `position`, the five `shadow` properties, `sublayers`, `sublayerTransform`, `transform`
    and `zPosition`, a fade for `backgroundFilters` and `compositingFilter`, and none for
    `doubleSided`. D2 says of `shadowPath` that it has no implicit animation; ours follows D2
    there. Its class, key path, `fromValue`, fill mode and timing
    function for each property, which properties have none, and whether a layer outside any
    window gets one, are `pending-probe` `quartzcore/animation:implicit`.
31. `addAnimation:forKey:` copies the animation; a second one under the same key replaces the
    first; a nil key adds without replacing (D2). `animationKeys` gives the order in which they
    are applied (D2); where a replaced one goes is `pending-probe` `quartzcore/animation:keys`,
    ours puts it last.
32. The delegate of an animation is held strongly. It gets `animationDidStart:` and
    `animationDidStop:finished:`; `finished` is NO when the animation was removed first (D2).
    On which thread and how long after the commit: `pending-probe`
    `quartzcore/animation:delegate`.

### Animation values

33. `CABasicAnimation` (D2): with `fromValue` and `toValue`, between them; `fromValue` and
    `byValue`, from the one to their sum; `byValue` and `toValue`, from the difference to the
    other; `fromValue` alone, from it to the layer's value; `toValue` alone, from the layer's
    value to it; `byValue` alone, from the layer's value to their sum; none, from the previous
    value to the current one.
34. `additive` adds the animation's value to the layer's, and concatenates transforms (D2); `cumulative` adds the end value of
    each earlier repeat (D2).
35. `CAKeyframeAnimation` (D2): `values`, or `path` for a point; `keyTimes` from 0 to 1;
    a timing function for each segment, which acts after the animation's own; calculation mode
    linear, discrete, paced, cubic or cubic paced, the paced ones ignoring `keyTimes` and
    `timingFunctions`; the first key time is 0 and the last 1, discrete ones are one more than
    the values, and a list that breaks a rule is ignored; the ends of a path's pieces are its
    key frames; the cubic ones are Catmull-Rom splines
    unless tension, continuity and bias are given (S3); `rotationMode` turns the layer along
    a path.
36. `CASpringAnimation` (D2): `mass` 1, `stiffness` 100, `damping` 10, `initialVelocity` 0 by
    default; the value follows a damped spring from `fromValue` to `toValue`;
    `settlingDuration` is the time it needs to come to rest: D2 gives 2.85 s for a damping of 5
    and just over 1 s for 15, which a rest within 1/1200 of the way reproduces; since macOS 14 it can also be
    made from a perceptual duration and a bounce. D2 gives no formula for that: ours has the
    stiffness (2π / duration)² and the damping 4π(1 - bounce) / duration, or
    4π / (duration (1 + bounce)) for a negative bounce. The curve at given times, the rule for
    `settlingDuration`, and how duration and bounce become stiffness and damping, are
    `pending-probe` `quartzcore/animation:spring`.
37. `CAAnimationGroup` runs its animations in its own time and cuts them at its duration (D2).
38. A `CAValueFunction` turns the animated number, or three numbers for `scale` and
    `translate`, into a transform (D2).
39. How each type is interpolated is **not measured** beyond "numbers linearly":
    `pending-probe` `quartzcore/animation:interpolate` prints the middle of two colors of
    different alpha, of two transforms a quarter turn apart and of two a three-quarter turn
    apart, of two paths, of `contents`, and of values that cannot be mixed. S2 is what we
    implement for transforms until the probe says otherwise.

### Transactions

40. Every change to a layer belongs to a transaction. Without an explicit one, an implicit one
    is made; it commits in a run-loop observer of order 2,000,000, before the loop waits and
    when it exits (O1 8939-8940; claim 34).
41. An explicit transaction commits at its `commit` when no change was waiting before its
    `begin`; otherwise its changes go with the implicit one. `flush` commits at once, but not
    from inside an explicit transaction (O1 8941-8944; claim 35).
42. On a thread without a run loop the commit happens as the thread ends (O1 8947; claim 36).
43. A commit does layout first, then display, each once for a layer however often it was
    changed (O1 8939, 8946; claim 68).
44. A completion block of a transaction without animations runs after `commit` has returned
    and before the run loop's observers of that turn (O1 8945). With a 0.25 s animation it ran
    251 ms after the commit (O1 8948). It runs when every animation added in its transaction
    has ended or was removed, on the main thread; a block that is replaced is called when what
    was added before is over (D2). For nested transactions in which order: `pending-probe` `quartzcore/animation:completion`.
45. `animationDuration` 0.25, `disableActions` NO, no timing function and no completion block
    are the defaults; a key is looked up in the innermost transaction first, then in those
    around it;
    `setValue:forKey:` keeps any key for the length of the transaction (D2). What a nested
    transaction reads for a key it did not set: `pending-probe`
    `quartzcore/animation:transaction-values`.
46. `+lock` and `+unlock` take a recursive lock that Core Animation itself holds while it
    reads or changes layers (D2).

### Contents and the window server

47. `contents` is a `CGImage`, or an `IOSurface` (D2). A surface used as contents is in use
    from the commit on; one that was replaced was free 23 ms later, once (O1 8950-8953;
    claim 37).
48. A layer's own drawing: `display` asks the delegate's `displayLayer:`, else makes a bitmap
    and calls `drawInContext:`, which asks the delegate's `drawLayer:inContext:` (D2).
49. The Mac's window server owns the service `com.apple.CARenderServer` (claim 4). Layers go
    to it with a commit and it draws them; a program that is stopped keeps its picture
    (claim 60).

### Display links

50. A display link ticks at the display's rate; its target time is one of its own steps after
    its time stamp; asked for 30 or 24 a second at 60 Hz it gives 30; it does not tick while
    its window is ordered out or off every display (O1 8974-8995; claims 55 to 57).
51. On macOS a display link comes from a view, a window or a screen
    (`displayLinkWithTarget:selector:`), since macOS 14 (D2).

## Design

### Parts

```
 program                                      render side
 AppKit, the program's own layers
   |
 Objective-C classes            src/objc      CALayer, CAAnimation, CATransaction, ...
   |  one table of properties
 model core (C11)               src/model     layers, values, transactions, actions, timing,
   |                                          animations, key paths, hit testing
   |  commit: bytes             src/commit    encoder            decoder (untrusted bytes)
   v                                              |                 |
                                             ------------------------
 render core (C11)              src/render    render tree, animation at frame time, walk,
   |                                          culling, damage, draw list
 backend                        src/backend   software (reference); a GPU one later
   |
 a bitmap, or a window's surface
```

- `Frameworks/QuartzCore` is one framework, one install name, one manifest (ADR-960).
- The Objective-C classes are thin: an object owns a core structure and its methods call C.
  Everything that can be wrong numerically is in C and is tested on any host, with exact
  values, where there is no objc4 (as ADR-400 did for the window server).
- No file under `src/model`, `src/commit`, `src/render` or `src/backend` includes a system
  header beyond C11's. They have no global state, no clock, no input or output: time is an
  argument, memory comes from an allocator that is passed in and every allocation may fail.
- Dependencies go one way: `values` <- `timing`, `transform`, `interpolate` <- `animation` <-
  `model`, `render`; `commit` knows `values` and the property table only; `backend` knows the
  draw list only.
- In code there is no brand prefix (ADR-161). Apple's public names are exactly Apple's; the
  core's names begin with `ca_`.

### One table of properties

`src/model/properties.def` has one row for each layer and animation property: its Apple name,
type, default, whether it animates, whether a change needs display or layout, and its number
on the wire. The accessors, `defaultValueForKey:`, key-value coding, the encoder, the decoder,
the render node and the interpolation are all made from it. A property is added in one place
and cannot be known to one part and not to another.

Values are `struct ca_value`: a tag and a number, point, size, rect, transform, color, or a
counted reference to something larger (an image, a path, an array). Numbers are `double` in
the model, as `CGFloat` is, and `float` in the draw list.

### The three trees

- **Model.** The `CALayer` objects of the program. A layer keeps the hot properties (geometry,
  opacity, flags) in fields and the rare ones (shadow, border, keys of the program's own) in a
  small sorted table, so a plain layer stays small. Target: at most 256 bytes for a layer with
  default style, measured in the benchmark.
- **Presentation.** Made on request: a copy by `initWithLayer:` with each animation of the
  layer put on at the layer's time of now. The same C function gives these values and the
  render side's, so both agree. One is kept for a layer within a transaction, so that two
  reads in one turn agree (claim 25 decides whether that is also macOS's rule).
- **Render.** Nodes in a render context, named by a 64-bit number the model gave each layer.
  Changed only by decoded commits. It is a value: a frame can be drawn from it without
  touching the model, on another thread or in another process.

### Transactions

- A stack for each thread. A change with an empty stack opens the implicit transaction and
  arms the commit: the run-loop observer of claim 40, or the thread's end (claim 42).
- A change is recorded as the layer and a bit for the property in the transaction, not as a
  copy of the value. A layer changed a hundred times is one entry.
- Commit, in this order: layout of what needs it, display of what needs it (claim 43), then
  the encoder walks the changed layers and writes one commit. Layout and display may change
  layers; the loop runs until nothing is left, with a bound, and then encodes.
- An action is looked up when the property is set (claim 29), so that it sees the old value.
- Completion blocks: a transaction counts the animations added in it; the block is called when
  the count reaches zero, at once after the commit if it never rose (claim 44).
- `+lock` is one recursive lock for the model of the process. The encoder holds it for the
  walk and not while bytes are sent or pixels drawn.

### The commit, and where the render tree lives

macOS commits to a render server in the window server's process (claim 49). **GRAPHYX does
the same, in two steps that use one format** (ADR-961):

1. A commit is always bytes, little-endian, fixed layouts, our own and private (ADR-07), in the
   way of `ws_wire`: a header (version, context, sequence number, the commit's time) and
   operations: make and free a layer; set properties (a mask and the values); set sublayers;
   set the mask layer; add and remove an animation; set the root; name an image. The decoder
   takes them as untrusted bytes and checks every count, index, size and number once, before
   anything is applied; a commit is applied whole or not at all.
2. Pixels never travel in a commit. An image is an IOSurface and goes as its port, beside the
   message (claims 25, 26).
3. **Phases 2 to 5: a local context.** The render core runs in the program. The bytes go from
   the encoder to the decoder in the same process. The backend draws into the window's back
   surface and the program gives that surface to the window server with the client half's
   existing commit. This needs nothing new from the window server, and it is also what
   `CARenderer` and `renderInContext:` are for good.
4. **Phase 6: the render server.** The same render core and backend run in WindowServer,
   behind a Mach service of its launchd job. A window's contents become a context number
   instead of a surface, and the server draws the context's tree straight into the display's
   buffer, without a copy for each window. Animations then go on while the program is busy or
   stopped, as on a Mac.

Why not only step 3: a stopped program would freeze its animations, every window would cost a
full copy each frame, and Chromium's `CAContext` and `CALayerHost` need layers that cross
processes. Why not only step 4: the window server's protocol and IOSurface are still being
built, and in-process drawing is needed in any case.

Animations are data in the commit. The program does not send frames: the render side computes
each frame's values from the time. The begin time of an animation is set by the program at the
commit (claim 5), so both sides compute the same values and the program can time
`animationDidStop:` and completion blocks with its own timer, without a message back.

### Drawing a frame

For one context, at time `T`:

1. **Animate.** Only nodes with animations are visited (a list). Each animation gives a value
   for its key path from `T`; ended ones are dropped.
2. **Walk.** Depth first, with the matrix, the opacity and the clip so far. A node that is
   hidden, has opacity 0, or lies outside the clip ends its whole subtree. Sublayers are
   sorted by `zPosition` only when one of them has one.
3. **Damage.** Each node remembers the rectangle it covered in the last frame. Old and new
   rectangles of changed nodes are the damage; more than 64 rectangles become their bounds,
   as in the window server.
4. **Draw list.** The walk writes a flat list of commands for what touches the damage: fill,
   image (with source rectangle, nine parts, filter), rounded rectangle, border, gradient,
   path coverage, shadow, and "begin group" and "end group" for what must first be drawn
   apart: group opacity over sublayers that overlap, a mask, `shouldRasterize`, a shadow of
   contents that are not opaque.
5. **Backend.** It executes the list. The software backend is the reference (ADR-962): a
   later GPU backend gets the same list and must give the same picture within a stated
   tolerance. Nothing above the list knows which backend runs.

What draws with CoreGraphics or CoreText (a layer's `drawInContext:`, text) is drawn by the
program into a backing store at display time. The render side only puts bitmaps and a few
exact shapes together, so it needs neither framework's drawing code and has less to check.
The one exception is a path's coverage (shape layers, `shadowPath`, continuous corners), which
must be computed for each frame of an animated path. There should be one path rasterizer in
the system: we ask CoreGraphics to give its own through an SPI header, and until that is
agreed the shape layer's phase draws paths in the program (open point 2).

### The software backend

- Pixels are 32-bit BGRA with colour multiplied by alpha, blended in the stored values by the
  formula of `ws_composite.h`, so that a layer drawn here and a window drawn there agree to
  the bit. Colour management and deeper formats come with the window server's.
- An image under a transform is sampled through the inverse matrix, nearest or bilinear by the
  layer's filter, with exact coverage on its edges where the layer asks for antialiasing. An
  image that is only moved by whole pixels takes the copy or blend path with no sampling.
- The frame is drawn in bands of rows. A band is the unit of work for more threads later and
  keeps the group buffers small. Opaque commands are found front to back first, so a pixel
  under an opaque layer is not drawn for the layers below it.
- Each inner loop exists as plain C, which is the definition, and as SSE2 and NEON code that
  must give the same bytes; the suite compares them on random rows.
- Blurs (shadows) are three box passes on a small mask, cached for a node until its shape
  changes.

### Pacing and display links

- In a local context the program draws a frame only when the tree changed or an animation is
  active. It draws for the time of the next refresh, which it knows from the window server's
  PRESENTED notices, and hands the surface over before the pacer's budget (W1 design, "Commits
  and frame timing").
- `CADisplayLink` is made from the same notices and `ws_pacer_divisor` (claim 50). Its logic is
  a small state machine in C without a clock (refresh in, tick out), tested on the host.
- In the render server the frame is part of the server's own, at the pacer's moment.

### Failure and limits

- Memory that runs out fails the one call and leaves the model, or the render tree, as it was.
- A commit that the decoder refuses changes nothing. In a local context that is a bug of ours
  and is reported loudly; in the render server the client is treated as the window server
  treats one that sends nonsense.
- The render side limits what one context may have (layers, depth, animations, key frames,
  path elements, group buffers, what a frame may cost) and refuses the commit that passes a
  limit. The numbers are fixed in phase 2 with the benchmark.
- After a window server restart the program has its model and sends it whole (ADR-400).

## Performance

A refresh is 16.67 ms at 60 Hz and 8.33 ms at 120 Hz. The window server needs up to 8 ms of
it to compose a full display (W1 design, "Budgets"). What QuartzCore may take, as goals:

| What | 60 Hz | 120 Hz |
|---|---|---|
| Set one property of a layer in a tree, action disabled | 100 ns | same |
| Set one animatable property, implicit animation made | 1 µs | same |
| Encode a commit of 1,000 changed layers | 0.5 ms | 0.25 ms |
| Decode and apply it | 0.5 ms | 0.25 ms |
| Values of 1,000 running animations for one frame | 0.3 ms | 0.15 ms |
| Walk 10,000 layers, 1,000 of them seen, with damage and draw list | 1 ms | 0.5 ms |
| Draw 100x20 points of damage, scale 2 | 0.2 ms | 0.1 ms |
| Draw a full 1710x1112 display at scale 2: 30 layers, half see-through, all moved | 6 ms | 3 ms |
| The same with one layer rotated and sampled bilinearly | 8 ms | 4 ms |
| A frame that nothing changed | no work | no work |

Measured of ours, model core alone without the classes on top (`quartzcore_model`, clang 18
-O2, Intel Xeon at 2.30 GHz, Linux, 2027-01-01, median of 100 runs): set `position` 19 ns, set
`cornerRadius` 23 ns, presentation values of 1,000 layers with one animation each 0.21 ms with
the copy of the layer, a layer of default style 208 bytes. The rest is not measured, and how long macOS takes for the first six is **not measured**
either: R357 times the ones a program can time on a Mac (set, commit, presentation values).
A goal is replaced by the Mac's number when that is lower.

**Benchmark plan.** Each suite has a `bench.c`, built with `-O2` and no sanitizer, which prints
the median and the worst of 100 runs beside the goal and never fails the test, as
`skylight_composite` does. What a suite checks and CI holds is counts of work (pixels written,
pixels blended, nodes visited, bytes encoded), which do not depend on the machine. Numbers go
into this file with the machine, compiler and date, first from this Linux machine, then from
the Mac that ran the probes, then from GRAPHYX in QEMU. No claim about speed is made before
its number is here.

## Phases

One pull request for each phase to `wp/quartzcore`, each with its suites.

| Phase | Contains | Needs |
|---|---|---|
| 0 | this document, ADR-960 to ADR-967, requests R350 to R357 and their probes | nothing |
| 1 | `CATransform3D`; timing functions; media timing; value functions; interpolation; basic, keyframe, spring and group animation values; key paths; the model core with layers, tree, actions and transactions; hit testing; the Objective-C classes of these without pixels. The public headers take the geometry types of `CoreFoundation/CFCGTypes.h`; the functions with `CGAffineTransform` wait for CoreGraphics' first pull request | objc4, Foundation F1 |
| 2 | the commit format, encoder and decoder with a fuzzer; the render tree; animation at frame time; `presentationLayer`; the walk, damage and draw list | phase 1 |
| 3 | the software backend; `display`, `drawInContext:` and contents from a `CGImage`; `renderInContext:`; `CARenderer` | CoreGraphics' bitmap context |
| 4 | the local context on a window: surfaces, the client half, commit with the window's changes; `CADisplayLink`; a boot test with a moving layer on QEMU's screen | IOSurface, SkyLight's exported functions, the run loop |
| 5 | shape, gradient, text, scroll, transform, replicator and tiled layers; constraints; transitions | CoreText for text; open point 2 |
| 6 | the render server in WindowServer; `CAContext`, `CALayerHost`, remote layers; restart | a change to the window server's protocol, with its owner |
| 7 | emitter layers; Metal layer and display link; EDR; a GPU backend | Metal, a GPU driver |

The run-loop observer of claim 40 needs CFRunLoop on GRAPHYX. Until a boot test shows it
there, phase 1 proves the transaction logic through the core's own entry points.
Phase 1 needs nothing of Foundation that is not in `main`: no key-value observing, no
`NSRunLoop`, `NSTimer`, `NSThread` or Foundation lock, and no archiving. Its lock and its
value for each thread come from pthread; completion timers and archiving come with the
phases that follow Foundation's.

### What phase 1 leaves out

The classes compile for both targets and have **not run** anywhere yet: this needs a Mac or a
booted GRAPHYX. `Tests/images/userland/quartzcore.m` is their first run, in the boot job. The C
core under them is what the host suites prove. In phase 1:

- `CGColor` and `CGPath` are kept and given back. Their numbers are not read before CoreGraphics
  has them, so an animation of a color or along a path times and ends, and shows no steps.
- An animation of a key that is no property of `CALayer` is kept and timed; its values do not
  reach `presentationLayer`.
- `display` calls the delegate's `displayLayer:` and makes no bitmap for `drawInContext:`.
- Key paths through other objects (`sublayers.name`) need Foundation's key-value coding.
- Missing: archiving, the functions with `CGAffineTransform`, `cornerCurveExpansionFactor`,
  scrolling, and the Info.plist keys of claim 20. Commits go nowhere before phase 2.
- The values of the string constants and the library's versions are not measured (R350).

## Tests

| What | Suite | Expected values from |
|---|---|---|
| Transforms | `Tests/host/quartzcore_transform` | the definitions of claims 14 to 17 computed a second, simple way in the test; the probe's bits once measured |
| Timing functions, media timing | `quartzcore_timing` | S1 solved by bisection to the last bit in the test; claims 3, 6, 7; the probe |
| Interpolation, animations, springs, key frames | `quartzcore_animation` | claims 33 to 38; the closed form of the spring; the probe |
| Model: tree, key paths, actions, transactions, hit testing | `quartzcore_model` | claims 19 to 31 and 40 to 46; a simple model in the test for random sequences |
| Commit format | `quartzcore_commit`, with `fuzz.c` | bytes written by hand from the table in the source; what decodes encodes to the same bytes |
| Render tree and draw list | `quartzcore_render`, with `fuzz.c` | a slow walk in the test |
| Software backend | `quartzcore_backend` | a slow drawing pixel by pixel from the formulas, random scenes from a fixed seed; SIMD against plain C |
| Display link | `quartzcore_link` | claim 50 |
| The Objective-C classes | on a Mac, our sources against Apple's, as `foundation_values` does; on GRAPHYX, the probes themselves | the probes' results files |

Suites follow the brief of `Docs/design/WINDOWSERVER-WORK.md`: warnings as errors, address and
undefined-behavior sanitizers, clang and gcc, a fresh build directory, a last line
`<suite>: <n> checks, 0 failed`.

## Probes

All use public API only, open at most a small window of their own, take no picture and read
nothing of other programs.

**The paused layer.** A layer with `speed` 0 shows its animations at `timeOffset` exactly.
With the layer paused, an animation added and `timeOffset` set to a chosen time, the
`presentationLayer` gives the value at that time with no clock in it. Most questions about
timing, curves and interpolation are asked this way, and the answers are exact numbers that
become expected values of the host suites.

| Request | Probe | Settles claims |
|---|---|---|
| R350 | `quartzcore/census` | the census: classes and their images, exported names, string constants |
| R351 | `quartzcore/values` (`default`, `timing-function`, `transform`, `key-path`, `key-path-transform`, `frame`, `hit-test`) | 11, 18, 19, 20, 22, 23, 27 |
| R352 | `quartzcore/animation` (`implicit`, `keys`, `default-duration`) | 4, 30, 31 |
| R353 | `quartzcore/animation` (`timing`, `timing-function-values`, `basic`, `begin-time`) | 5, 6, 7, 8, 13, 33, 34, 37 |
| R354 | `quartzcore/animation` (`interpolate`, `keyframe`) | 35, 38, 39 |
| R355 | `quartzcore/animation` (`spring`) | 36 |
| R356 | `quartzcore/animation` (`presentation`, `delegate`, `completion`, `transaction-values`) | 25, 32, 44, 45 |
| R357 | `quartzcore/speed` | the first six rows of "Performance", on a Mac |

## Open points

1. Every `pending-probe` above. Phase 1 is written from the documented behavior and S1 to S3;
   a results file then replaces choices by measurements, and each difference is a change with
   its test.
2. One path rasterizer for CoreGraphics and the render side, through an SPI header of
   CoreGraphics. To be agreed with the CoreGraphics work before phase 5.
3. The window server's part of phase 6: a window whose contents are a context, drawn by the
   render core inside the server's frame. To be designed with the window server's owner; it
   changes `ws_wire.h` and `ws_server.h`.
4. Colour spaces, deep and wide colour, and HDR: after the window server's.
5. Core Image filters (`filters`, `backgroundFilters`, `compositingFilter`, a transition's
   `filter`): kept as values, not drawn. Core Image is a framework of its own and is not
   planned yet.
6. Archiving layers and animations (`NSSecureCoding`): when Foundation's archivers are in
   `main`.
7. What is on the glass: antialiasing of edges, the shape of a shadow, the continuous corner
   curve. A probe may not take a picture of the screen, but it may draw its own layer tree
   with `renderInContext:` into its own bitmap; a request for that comes with phase 3.
