// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// quartzcore/census: what QuartzCore is as a library. Which libraries it links, the names
// it exports, the Objective-C classes its image registers with their superclasses, in
// which image each public class lives, and the text of every public string constant.
// Only load commands and the Objective-C runtime's public functions are read; no
// instruction bytes.

#include "../qc.h"

#include "../../windowserver/macho.h"
#include <objc/runtime.h>

static const char *const image_path =
    "/System/Library/Frameworks/QuartzCore.framework/Versions/A/QuartzCore";

static int name_order(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void libraries_and_exports(void)
{
    intptr_t slide = 0;
    const struct mach_header_64 *mh = macho_image(image_path, &slide);
    must(mh != NULL, "QuartzCore image");
    __block unsigned linked = 0;
    macho_dylibs(mh, ^(const char *kind, const char *name, uint32_t current, uint32_t compat) {
      linked++;
      probe_note("link", "kind=%s name=%s current=%u.%u.%u compatibility=%u.%u.%u", kind, name,
                 current >> 16, (current >> 8) & 255, current & 255, compat >> 16,
                 (compat >> 8) & 255, compat & 255);
    });
    probe_note("link-count", "libraries=%u", linked);
    __block unsigned all = 0;
    __block unsigned classes = 0;
    __block unsigned reexported = 0;
    bool ok = macho_exports(
        mh, slide, ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
          (void)ordinal;
          all++;
          if (strncmp(name, "_OBJC_CLASS_$_", 14) == 0)
              classes++;
          if (imported[0] != '\0')
              reexported++;
          probe_note("export", "name=%s flags=%llu from=%s", name, (unsigned long long)flags,
                     imported[0] ? imported : "-");
        });
    probe_note("export-count", "read=%d names=%u classes=%u re-exported=%u", ok, all, classes,
               reexported);
}

static void image_classes(void)
{
    const char *image = class_getImageName([CALayer class]);
    must(image != NULL, "class_getImageName");
    unsigned count = 0;
    const char **names = objc_copyClassNamesForImage(image, &count);
    must(names != NULL, "objc_copyClassNamesForImage");
    qsort(names, count, sizeof(*names), name_order);
    for (unsigned i = 0; i < count; i++) {
        Class c = objc_getClass(names[i]);
        Class s = c ? class_getSuperclass(c) : Nil;
        probe_note("class", "name=%s super=%s", names[i], s ? class_getName(s) : "-");
    }
    probe_note("class-count", "classes=%u", count);
    free(names);
}

// Where each class of the public documentation lives, or that it is not there.
static void public_classes(void)
{
    static const char *const names[] = {
        "CALayer",
        "CAAnimation",
        "CAPropertyAnimation",
        "CABasicAnimation",
        "CAKeyframeAnimation",
        "CASpringAnimation",
        "CAAnimationGroup",
        "CATransition",
        "CAMediaTimingFunction",
        "CAValueFunction",
        "CATransaction",
        "CADisplayLink",
        "CARenderer",
        "CAShapeLayer",
        "CAGradientLayer",
        "CATextLayer",
        "CAScrollLayer",
        "CATransformLayer",
        "CAReplicatorLayer",
        "CATiledLayer",
        "CAConstraint",
        "CAConstraintLayoutManager",
        "CAEmitterLayer",
        "CAEmitterCell",
        "CARemoteLayerClient",
        "CARemoteLayerServer",
        "CAMetalLayer",
        "CAMetalDisplayLink",
        "CAEDRMetadata",
        "CAOpenGLLayer",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        Class c = objc_getClass(names[i]);
        if (c == Nil) {
            probe_note("public-class", "name=%s present=0", names[i]);
            continue;
        }
        const char *image = class_getImageName(c);
        const char *leaf = image ? strrchr(image, '/') : NULL;
        Class s = class_getSuperclass(c);
        probe_note("public-class", "name=%s present=1 super=%s image=%s instance-size=%zu",
                   names[i], s ? class_getName(s) : "-", leaf ? leaf + 1 : "-",
                   class_getInstanceSize(c));
    }
}

#define CONSTANT(name) probe_note("constant", "name=%s value=\"%s\"", #name, [(name) UTF8String])

static void constants(void)
{
    CONSTANT(kCAFillModeForwards);
    CONSTANT(kCAFillModeBackwards);
    CONSTANT(kCAFillModeBoth);
    CONSTANT(kCAFillModeRemoved);
    CONSTANT(kCAMediaTimingFunctionLinear);
    CONSTANT(kCAMediaTimingFunctionEaseIn);
    CONSTANT(kCAMediaTimingFunctionEaseOut);
    CONSTANT(kCAMediaTimingFunctionEaseInEaseOut);
    CONSTANT(kCAMediaTimingFunctionDefault);
    CONSTANT(kCAValueFunctionRotateX);
    CONSTANT(kCAValueFunctionRotateY);
    CONSTANT(kCAValueFunctionRotateZ);
    CONSTANT(kCAValueFunctionScale);
    CONSTANT(kCAValueFunctionScaleX);
    CONSTANT(kCAValueFunctionScaleY);
    CONSTANT(kCAValueFunctionScaleZ);
    CONSTANT(kCAValueFunctionTranslate);
    CONSTANT(kCAValueFunctionTranslateX);
    CONSTANT(kCAValueFunctionTranslateY);
    CONSTANT(kCAValueFunctionTranslateZ);
    CONSTANT(kCAGravityCenter);
    CONSTANT(kCAGravityTop);
    CONSTANT(kCAGravityBottom);
    CONSTANT(kCAGravityLeft);
    CONSTANT(kCAGravityRight);
    CONSTANT(kCAGravityTopLeft);
    CONSTANT(kCAGravityTopRight);
    CONSTANT(kCAGravityBottomLeft);
    CONSTANT(kCAGravityBottomRight);
    CONSTANT(kCAGravityResize);
    CONSTANT(kCAGravityResizeAspect);
    CONSTANT(kCAGravityResizeAspectFill);
    CONSTANT(kCAFilterNearest);
    CONSTANT(kCAFilterLinear);
    CONSTANT(kCAFilterTrilinear);
    CONSTANT(kCACornerCurveCircular);
    CONSTANT(kCACornerCurveContinuous);
    CONSTANT(kCAContentsFormatRGBA8Uint);
    CONSTANT(kCAContentsFormatRGBA16Float);
    CONSTANT(kCAContentsFormatGray8Uint);
    CONSTANT(kCAOnOrderIn);
    CONSTANT(kCAOnOrderOut);
    CONSTANT(kCATransition);
    CONSTANT(kCATransitionFade);
    CONSTANT(kCATransitionMoveIn);
    CONSTANT(kCATransitionPush);
    CONSTANT(kCATransitionReveal);
    CONSTANT(kCATransitionFromRight);
    CONSTANT(kCATransitionFromLeft);
    CONSTANT(kCATransitionFromTop);
    CONSTANT(kCATransitionFromBottom);
    CONSTANT(kCAAnimationLinear);
    CONSTANT(kCAAnimationDiscrete);
    CONSTANT(kCAAnimationPaced);
    CONSTANT(kCAAnimationCubic);
    CONSTANT(kCAAnimationCubicPaced);
    CONSTANT(kCAAnimationRotateAuto);
    CONSTANT(kCAAnimationRotateAutoReverse);
    CONSTANT(kCATransactionAnimationDuration);
    CONSTANT(kCATransactionDisableActions);
    CONSTANT(kCATransactionAnimationTimingFunction);
    CONSTANT(kCATransactionCompletionBlock);
    CONSTANT(kCAFillRuleNonZero);
    CONSTANT(kCAFillRuleEvenOdd);
    CONSTANT(kCALineJoinMiter);
    CONSTANT(kCALineJoinRound);
    CONSTANT(kCALineJoinBevel);
    CONSTANT(kCALineCapButt);
    CONSTANT(kCALineCapRound);
    CONSTANT(kCALineCapSquare);
    CONSTANT(kCAGradientLayerAxial);
    CONSTANT(kCAGradientLayerRadial);
    CONSTANT(kCAGradientLayerConic);
    CONSTANT(kCATruncationNone);
    CONSTANT(kCATruncationStart);
    CONSTANT(kCATruncationEnd);
    CONSTANT(kCATruncationMiddle);
    CONSTANT(kCAAlignmentNatural);
    CONSTANT(kCAAlignmentLeft);
    CONSTANT(kCAAlignmentRight);
    CONSTANT(kCAAlignmentCenter);
    CONSTANT(kCAAlignmentJustified);
    CONSTANT(kCAScrollNone);
    CONSTANT(kCAScrollVertically);
    CONSTANT(kCAScrollHorizontally);
    CONSTANT(kCAScrollBoth);
    CONSTANT(kCAEmitterLayerPoint);
    CONSTANT(kCAEmitterLayerLine);
    CONSTANT(kCAEmitterLayerRectangle);
    CONSTANT(kCAEmitterLayerCuboid);
    CONSTANT(kCAEmitterLayerCircle);
    CONSTANT(kCAEmitterLayerSphere);
    CONSTANT(kCAEmitterLayerPoints);
    CONSTANT(kCAEmitterLayerOutline);
    CONSTANT(kCAEmitterLayerSurface);
    CONSTANT(kCAEmitterLayerVolume);
    CONSTANT(kCAEmitterLayerUnordered);
    CONSTANT(kCAEmitterLayerOldestFirst);
    CONSTANT(kCAEmitterLayerOldestLast);
    CONSTANT(kCAEmitterLayerBackToFront);
    CONSTANT(kCAEmitterLayerAdditive);
    CAFrameRateRange r = CAFrameRateRangeDefault;
    probe_note("constant", "name=CAFrameRateRangeDefault minimum=%g maximum=%g preferred=%g",
               (double)r.minimum, (double)r.maximum, (double)r.preferred);
    probe_note("constant", "name=CATransform3D size=%zu", sizeof(CATransform3D));
    probe_note("constant", "name=CATransform3DIdentity value=%s",
               qc_transform(CATransform3DIdentity).UTF8String);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(60);
    @autoreleasepool {
        libraries_and_exports();
        image_classes();
        public_classes();
        constants();
    }
    return 0;
}
