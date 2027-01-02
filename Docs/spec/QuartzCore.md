<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# QuartzCore 26.5

The parity target is macOS 26.5's `QuartzCore.framework` (Core Animation) on x86_64 and
arm64: the same public classes, functions, constants and behavior, so that a program's layers
look and move as on a Mac. This document is the census, the behavior as far as it is known,
the design, the performance plan and the phases.
Why each choice was made is in ADR-960 to ADR-967.

Three words are used with one meaning each. **Measured**: a probe on a Mac printed it, and the
line is cited. **Documented**: Apple's public documentation or a public header says it.
**Not measured**: neither; code written from it is a choice of ours, and a request in "Probes" asks
for it.

## Sources

| Id | Source |
|---|---|
| D1 | Apple, "Core Animation Programming Guide" (developer.apple.com, documentation archive), with its appendices "Layer Style Property Animations", "Animatable Properties" and "Key-Value Coding Extensions" |
| D2 | Apple, Core Animation API reference, `developer.apple.com/documentation/quartzcore`, one page for each class, protocol, function and constant |
| D3 | Names, types and constant values of the public macOS 26.5 SDK headers of QuartzCore, as the reference pages of D2 give them. No header text is copied (ADR-310) |
| O1 | probes `Tests/probes/windowserver/*`, macOS 26.6.2 (25G83), Mac16,12, `Tests/probes/results/20261229T174502Z-Mac16,12-25G83-disk.txt`; a number after it is a line of that file |
| O2 | probes `Tests/probes/quartzcore/*`, macOS 26.3 (25D125), SDK 26.5, Mac15,6, arm64 and x86_64 under Rosetta, `Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt`; the lines are named by their first word and `case` |
| W1 | `Docs/spec/windowserver.md`; "claim n" is its claim n |
| S1 | W3C, "CSS Easing Functions Level 1": the cubic Bézier easing function with the input on the x axis |
| S2 | W3C, "CSS Transforms Module Level 2", sections on decomposing and interpolating a 4x4 matrix |
| S3 | D. Kochanek and R. Bartels, "Interpolating splines with local tension, continuity, and bias control", SIGGRAPH 1984 |
| S4 | The Chromium project's own source (BSD-3-Clause), `ui/base/cocoa/remote_layer_api.h`: which private QuartzCore names that program declares and uses. Read only for the names it imports |

O1 is from macOS 26.6.2 on one arm64 Mac, as all of W1, and O2 from macOS 26.3 on another. No
Mac with 26.5 and none with an x86_64 processor has run the checks; until one does, its values
are taken to be those of O1 and O2.

## Census

### What a program links

The install name is `/System/Library/Frameworks/QuartzCore.framework/Versions/A/QuartzCore`
(D3). QuartzCore links 28 libraries on the Mac studied (O1, the `link` lines; study row 1.7).
It exports 1,963 names and has 145 classes, its current version is 1194.10.15 and its
compatibility version 1.2.0. It exports CoreImage, CoreVideo and libobjc again as its own; ours
does once the first two exist (O2 `link`, `export`, `class`, R350).

An object of `CALayer` has 32 bytes there, of `CAAnimation` 24, of `CATransaction` 8 (O2
`public-class`); ours has 16 for `CALayer`. `class_getInstanceSize` shows this to a program.
Nothing else depends on it: the variables of a subclass are found through offsets that the
runtime sets when it loads the class. So ours is not padded.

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
  those of the later layer classes. Their names are in D2, their values in O2 `constant`. The 62 of
  phase 1 are the same in ours.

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

Each claim has its source.

### Time

1. `CACurrentMediaTime()` is the host's absolute time in seconds: `mach_absolute_time`
   converted (D2).
2. Every layer and animation has `beginTime` 0, `duration` 0 (a layer: infinity, O2 `default`), `speed` 1, `timeOffset` 0,
   `repeatCount` 0, `repeatDuration` 0, `autoreverses` NO and `fillMode` removed (D2).
3. Time goes down a tree: from the parent's time `tp`, the local time is
   `t = (tp - beginTime) * speed + timeOffset` (D1, "Customizing the Timing of an
   Animation"; D2 `CAMediaTiming`).
4. An animation whose `duration` is 0 or negative takes the duration of the transaction it is added in,
   0.25 s unless set (D2), at once when it is added (O2 `default-duration`).
5. An animation whose `beginTime` is 0 begins at the layer's time at which its transaction
   commits (D1): `animationForKey:` reads 0 until then, and afterwards a time 0.011 ms before the
   program saw the commit end. The first frame does not change it (O2 `begin-time`).
6. One run of an animation lasts `duration`; with `autoreverses` it is followed by the same
   run backwards. `repeatCount` repeats that unit, also by a fraction; `repeatDuration`
   instead gives the whole length. Setting both is undefined (D2).
7. Before its begin an animation shows its first value with fill mode backwards or both, and
   nothing otherwise. After its end it shows its last value with forwards or both. With
   `removedOnCompletion` YES, the default, it is then removed (D2).
   The time does not go quite to the end: it is held 1e-6 s before it. The end itself still shows
   the last value, whatever the fill mode. The progress passes through a 32-bit float, so a ramp
   from 0 to 1 ends at 0.99999898672 (O2 `timing`).
8. `timeOffset` moves the place inside the run, which wraps around; `speed` 0 stands at it. A
   negative speed plays from the end backwards, for `duration / |speed|`. With `autoreverses` a
   `repeatCount` of 1.5 shows forth, back and forth (O2 `timing`).
9. A layer with `speed` 0 stands still at `timeOffset`; this is how programs pause and scrub
   (D1, "Pausing and Resuming Animations").

### Timing functions

10. A timing function is a cubic Bézier curve from (0,0) to (1,1) with two control points;
    the input is the x of the curve and the output its y (D2; S1 gives the mathematics).
11. The named functions have these control points (D2): linear (0,0) (1,1); ease-in (0.42,0)
    (1,1); ease-out (0,0) (0.58,1); ease-in-ease-out (0.42,0) (0.58,1); default (0.25,0.1)
    (0.25,1). They are floats, and asking twice for a name gives the same object (O2
    `timing-function`).
12. A `CAAnimation` without a timing function is linear (D2).
13. The curve is solved by Newton steps from s = x, at most 8, until x is hit to 1e-5; only then by
    bisection. The y is held in 0 to 1, so control points outside do not overshoot. This gives
    all 12 curves of O2 `timing-function-values` to within 1e-6.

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
18. The entries of our results are those of O2 `transform` to 1e-15, products and inverses to
    1e-14. Right angles and whole turns are exact: 2π gives the identity, although 7 radians are
    not brought into one turn. An axis of length 1e-9 counts as none and one of length 1 does not;
    where the limit lies is **not measured** (ours: 1e-8). `IsIdentity` and `IsAffine` ask for
    exact entries.

### Layers

19. A layer's geometry is `bounds`, `position`, `anchorPoint` (unit), `anchorPointZ`,
    `zPosition`, `transform` and, for its sublayers, `sublayerTransform`. `frame` is derived:
    the bounds carried into the superlayer by the transform about the anchor point; setting it
    sets `position` and the size of `bounds` (D1, "Layer Geometry"). The position becomes
    `origin + anchorPoint * size` of the rectangle also when the layer is turned: turned a quarter
    about its corner and given (0,0,30,80), a layer then has the frame (-30,0,30,80) (O2 `frame`).
    Measured with the anchor points (0,0) and the middle only.
20. Default values (D2; O2 `default`):

    | Property | Default | Property | Default |
    |---|---|---|---|
    | `bounds`, `position` | zero | `anchorPoint` | (0.5, 0.5) |
    | `zPosition`, `anchorPointZ` | 0 | `transform`, `sublayerTransform` | identity |
    | `hidden` | NO | `doubleSided` | YES |
    | `geometryFlipped` | NO | `masksToBounds` | NO |
    | `opacity` | 1 | `opaque` | NO |
    | `contents` | nil | `contentsRect` | (0, 0, 1, 1) |
    | `contentsGravity` | `resize` | `contentsScale` | 1 |
    | `contentsCenter` | (0, 0, 1, 1) | `contentsFormat` | `RGBA8` |
    | `minificationFilter`, `magnificationFilter` | `linear` | `minificationFilterBias` | 0 |
    | `backgroundColor` | nil | `cornerRadius` | 0 |
    | `maskedCorners` | all four | `cornerCurve` | `circular` |
    | `borderWidth` | 0 | `borderColor` | opaque black |
    | `shadowColor` | opaque black | `shadowOpacity` | 0 |
    | `shadowOffset` | (0, -3) | `shadowRadius` | 3 |
    | `shadowPath`, `mask` | nil | `edgeAntialiasingMask` | all four edges |
    | `shouldRasterize` | NO | `rasterizationScale` | 1 |
    | `needsDisplayOnBoundsChange` | NO | `drawsAsynchronously` | NO |
    | `allowsEdgeAntialiasing`, `allowsGroupOpacity` | YES, YES, unless the program's Info.plist says otherwise (`UIViewEdgeAntialiasing`, `UIViewGroupOpacity`) | `autoresizingMask` | 0 |
    | `filters`, `backgroundFilters`, `compositingFilter` | nil | `actions`, `style`, `name`, `delegate`, `layoutManager` | nil |

21. A layer is a container for any key: `setValue:forKey:` of an unknown key keeps the value,
    and a subclass may declare a `@dynamic` property, for which the accessors are made at
    run time. `+defaultValueForKey:` gives the value of a key never set (D1, "Key-Value
    Coding Extensions"): nil where that is 0 or the identity, but NO for the switches, and
    integers where the property itself is a float or a double (O2 `default`). A subclass's
    `initWithLayer:` gets a layer without the values, which are set after it (O2 `key-path`
    `case=init-with-layer`).
22. Key paths reach into structures (D1, the same appendix; O2 `key-path`). Others raise
    `NSUnknownKeyException`:

    | Type | Fields |
    |---|---|
    | `CGPoint` | `x`, `y` |
    | `CGSize` | `width`, `height` |
    | `CGRect` | `origin`, `origin.x`, `origin.y`, `size`, `size.width`, `size.height` |
    | `CATransform3D` | `rotation.x`, `rotation.y`, `rotation.z`, `rotation` (the z), `scale.x`, `scale.y`, `scale.z`, `scale` (the mean of the three), `translation.x`, `translation.y`, `translation.z`, `translation` (a size: x and y) |

23. A transform is taken apart into a translation, a shear, three scales and a turn about x, then
    y, then z. The scales are those of upright axes. A mirrored matrix has all three scales
    negative and is turned half about x. Setting one part puts the others together again (O2
    `key-path-transform`, 166 values to 1e-14). Of the two sets of angles that give a turn, ours
    takes the one with the smaller angles; that macOS always does is **not measured**, only for
    100° about y.
24. The model tree keeps what the program set. A layer reads back a new value at once, also
    while an animation shows another (O1 8948; claim 68). `presentationLayer` gives a copy with
    the values on screen now; `modelLayer` leads back (D2).
25. `presentationLayer` is nil for a layer in no window and before the commit that brings it there.
    Two calls in one turn give the same object, the next turn another one (O2 `presentation`).
    The superlayer, sublayers and mask of a presentation layer are presentation layers too (D2).
    In the core a tree is *hosted* when something shows it, and a commit marks its layers as
    shown.
26. Sublayers are drawn in the order of `zPosition`, and in array order where that is equal
    (D1). A plain layer flattens its sublayers into its own plane; only `CATransformLayer`
    keeps depth (D2).
27. `hitTest:` takes a point in the superlayer's coordinates and gives the farthest descendant
    that contains it; `containsPoint:` takes one in the layer's own (D2). Sublayers are hit
    outside the layer's bounds too, unless it has `masksToBounds`, and the one with the greater
    `zPosition` first. Hidden layers and those of opacity 0 are not hit, nor what the mask does
    not cover (O2 `hit-test`).

### Actions and implicit animation

28. When a property changes, when a layer enters or leaves a tree (`kCAOnOrderIn`,
    `kCAOnOrderOut`) and when sublayers are replaced (`kCATransition`), the layer asks
    `actionForKey:` and sends the answer `runActionForKey:object:arguments:`, unless the
    transaction has `disableActions` (D2).
29. `actionForKey:` searches in this order and stops at the first answer. `NSNull` becomes nil
    "before continuing" (D2) and ends the search with no action (O2 `implicit`
    `case=delegate-null`, `actions-null`): the delegate's `actionForLayer:forKey:`; the layer's
    `actions`; the `actions` dictionary in `style`; `+defaultActionForKey:`; the implicit
    action of Core Animation for that key, if it has one (D2).
30. The implicit action is an animation from the old value to the new, with the transaction's
    duration and timing function (D1). D1 (its table B-1) names a basic animation for
    `anchorPoint`, `backgroundColor`, `borderColor`, `borderWidth`, `bounds`, `contents`,
    `contentsRect`, `cornerRadius`, `filters`, `hidden`, `mask`, `masksToBounds`, `opacity`,
    `position`, the five `shadow` properties, `sublayers`, `sublayerTransform`, `transform`
    and `zPosition`, a fade for `backgroundFilters` and `compositingFilter`, and none for
    `doubleSided`. D2 says of `shadowPath` that it has no implicit animation; ours follows D2
    there. Measured (O2 `implicit`): only a layer that is shown gets one. It is a
    `CABasicAnimation` with the value on screen as `fromValue`, no `toValue`, fill mode backwards,
    the function `default` and the duration 0, which `addAnimation:forKey:` fills in; or a
    `CATransition` of type `fade` for `hidden`, `masksToBounds`, `mask`, `sublayers` and the three
    filter properties. A `backgroundColor` that was nil gets none, nor do `contentsGravity`,
    `doubleSided`, `shadowPath`, `shouldRasterize`, `rasterizationScale`, `name` and the timing.
31. `addAnimation:forKey:` copies the animation; a second one under the same key replaces the
    first; a nil key adds without replacing (D2). `animationKeys` gives the order in which they
    are applied (D2); a replaced one goes to the end. The layer's copy cannot be changed: a
    setter raises `CAAnimationImmutable` (O2 `keys`).
32. The delegate of an animation is held strongly. It gets `animationDidStart:` and
    `animationDidStop:finished:`; `finished` is NO when the animation was removed first (D2).
    Both come on the main thread, the first 0.1 ms after the commit, the second 1.3 ms after the
    end of an animation of 0.2 s (O2 `delegate`).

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
    a path. Measured (O2 `keyframe`): one value does nothing; the key times need not reach 0 and
    1, the ends then hold; a discrete list may have as many times as values or one more; on a
    discrete path each piece stands for its beginning; a cubic spline goes on at its ends with the
    last difference; cubic paced is paced by straight distances. Within 0.001 of a key time the
    key's value is shown: the limit on a Mac is between 0.0004 and 0.0068. The length of a cubic
    piece is the mean of chord and control polygon, halved until they differ by 2%, which gives
    the Mac's length of the probe's path; whether its limit is relative is **not measured**.
36. `CASpringAnimation` (D2): `mass` 1, `stiffness` 100, `damping` 10, `initialVelocity` 0 by
    default; the value follows a damped spring from `fromValue` to `toValue`;
    `settlingDuration` is the time it needs to come to rest. Measured (O2 `spring`): with the
    decay `d = damping / (2 mass)`, the swinging frequency `w` and `b = (d - velocity) / w`, a
    swinging spring rests after `ln(1000 (1 + |b|)) / d`; a critical one and a slow one after the
    first multiple of 0.1 s at which less than 0.001 is left; one without damping never. Since
    macOS 14 it can also be made from a perceptual duration and a bounce: stiffness
    (2π / duration)², damping 4π(1 - bounce) / duration, or 4π / (duration (1 + bounce)) for a
    negative bounce. **Known difference:** for 0.5 s and a bounce of -0.3 a Mac gives a settling
    time of 1.1 s and ours 1.4 s. It is the only overdamped spring of that kind in O2, so its
    rule is not known; `quartzcore_measured` prints the difference on each run.
37. `CAAnimationGroup` runs its animations in its own time and cuts them at its duration (D2).
38. A `CAValueFunction` turns the animated number, or three numbers for `scale` and
    `translate`, into a transform (D2).
39. Numbers, points, sizes, rectangles and the components of a color are mixed one by one, a color
    without regard to its alpha; switches are on as soon as the number is not 0; strings and
    `contents` change at the half (O2 `interpolate`). Transforms are mixed as in S2, with these
    differences: the scales are the lengths of the rows, the shears are mixed in the rows of
    length 1, a mirrored matrix flips x alone, and a half turn goes the negative way around. How
    mirrored y and z are mixed is **not measured**.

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
    was added before is over (D2). The block of a nested transaction runs before that of the one
    around it (O2 `completion`).
45. `animationDuration` 0.25, `disableActions` NO, no timing function and no completion block
    are the defaults; a key is looked up in the innermost transaction first, then in those
    around it;
    `setValue:forKey:` keeps any key for the length of the transaction (D2). The commit of the
    outermost gives the defaults back, and so does a flush for the implicit one (O2
    `transaction-values`).
46. `+lock` and `+unlock` take a recursive lock that Core Animation itself holds while it
    reads or changes layers (D2). Whether it holds it during `layoutSublayers` and `display`,
    and what becomes of a commit that an exception from there ends, is not measured (R363).
    On 26.6.2 an exception from the layout of an AppKit view ended the program by a trap; that
    check had no run without the exception to compare with, so it is likely and not proved.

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
  walk and not while bytes are sent or pixels drawn. No code of the program runs under it:
  `layoutSublayers`, `display`, actions and the making of a presentation layer are called
  without it, and what the core lets go of is released after it. So that code may wait for
  another thread that uses layers. A layer that its last owner has let go of on another thread
  is passed over.
- An exception from layout or display goes on to whoever asked for the commit. The transaction
  ends, and what was not sent goes with the next commit. **Open:** a Mac probably ends the
  program here (claim 46). Nothing in the commit holds the exception back, so what follows
  is decided by who calls; the rule is set when R363 is answered.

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
the copy of the layer, a layer of default style 216 bytes. The rest is not measured.

Measured of macOS 26.3 (O2 `speed`, arm64, median of 30 runs): make a layer 314 ns, set `position`
without actions 226 ns, set `opacity` with its implicit animation 1,589 ns, read `opacity` 10 ns,
add a basic animation 456 ns, `presentationLayer` 146 ns, commit 1,000 changed layers 0.29 ms and
1,000 new ones 2.1 ms. These go through the Objective-C classes on another processor, so they
cannot be compared with the numbers above; ours are timed the same way once the classes run.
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
- Nothing shows a layer yet: a tree counts as shown after the private `setHosted:`, which the
  window of phase 4 and `CARenderer` will call. Until then no layer of a program has a
  presentation layer or an implicit animation, as on a Mac without a window.

## Tests

| What | Suite | Expected values from |
|---|---|---|
| Transforms | `Tests/host/quartzcore_transform` | the definitions of claims 14 to 17 computed a second, simple way in the test |
| Timing functions, media timing | `quartzcore_timing` | S1 solved by bisection to the last bit in the test; claims 3, 6, 7, 8 and 13 |
| Interpolation, animations, springs, key frames | `quartzcore_animation` | claims 33 to 38; the closed form of the spring |
| All of these against a Mac | `quartzcore_measured` | 456 cases of O2, each set up as its probe does; known differences are printed by name |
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

R350 to R357 are answered by O2. Open:

| Request | Asks | Claims |
|---|---|---|
| R358 | the settling time of overdamped springs made from a duration and a bounce | 36 |
| R359 | the angles read from turns beyond a quarter; mixing of matrices mirrored in y and z | 23, 39 |
| R360 | the limit at which a path's piece is halved, and the one around a key time | 35 |
| R361 | the shortest axis of `MakeRotation`; the frame of a turned layer with other anchor points | 18, 19 |
| R362 | the delegate and `actions` of a layer that is not shown; `sublayers` after `addSublayer:` | 28, 30 |
| R363 | other threads during layout and display; an exception from layout | 46 |

## Open points

1. What is marked **not measured** above, as R358 to R363 ask it. A results file
   replaces a choice by a measurement, and each difference is a change with its test.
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
