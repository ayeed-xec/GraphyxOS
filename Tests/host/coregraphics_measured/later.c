// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The functions and names that the probes use and that come in a later phase. Each does nothing,
// so its lines are differences of the kind `later`. One that exists in CoreGraphics must go from
// here: then it is defined twice and the suite does not link.

#include <CoreGraphics/CoreGraphics.h>
#include <string.h>

#define LATER(result, name, ...)                                                                   \
    result name(__VA_ARGS__)                                                                       \
    {                                                                                              \
        result nothing;                                                                            \
        memset(&nothing, 0, sizeof nothing);                                                       \
        return nothing;                                                                            \
    }
#define LATER_VOID(name, ...)                                                                      \
    void name(__VA_ARGS__) {}
#define LATER_NAME(name) const CFStringRef name = CFSTR(#name);

// Colours and their spaces.
LATER(CGColorRef, CGColorCreateGenericCMYK, CGFloat c, CGFloat m, CGFloat y, CGFloat k, CGFloat a)
LATER(CGColorRef, CGColorCreateGenericGray, CGFloat gray, CGFloat a)
LATER(CGColorRef, CGColorCreateGenericRGB, CGFloat r, CGFloat g, CGFloat b, CGFloat a)
LATER(CFDataRef, CGColorSpaceCopyICCData, CGColorSpaceRef space)
LATER(CGColorSpaceRef, CGColorSpaceCreateCalibratedGray, const CGFloat white[3],
      const CGFloat black[3], CGFloat gamma)
LATER(CGColorSpaceRef, CGColorSpaceCreateCalibratedRGB, const CGFloat white[3],
      const CGFloat black[3], const CGFloat gamma[3], const CGFloat matrix[9])
LATER(CGColorSpaceRef, CGColorSpaceCreateIndexed, CGColorSpaceRef base, size_t last,
      const unsigned char *table)
LATER(CGColorSpaceRef, CGColorSpaceCreateLab, const CGFloat white[3], const CGFloat black[3],
      const CGFloat range[4])
LATER(CGColorSpaceRef, CGColorSpaceCreatePattern, CGColorSpaceRef base)
LATER(bool, CGColorSpaceIsHDR, CGColorSpaceRef space)
LATER(bool, CGColorSpaceIsHLGBased, CGColorSpaceRef space)
LATER(bool, CGColorSpaceIsPQBased, CGColorSpaceRef space)
LATER(bool, CGColorSpaceUsesITUR_2100TF, CGColorSpaceRef space)
LATER_VOID(CGContextSetCMYKFillColor, CGContextRef c, CGFloat cyan, CGFloat magenta, CGFloat yellow,
           CGFloat black, CGFloat a)
LATER_NAME(kCGColorSpaceACESCGLinear)
LATER_NAME(kCGColorSpaceAdobeRGB1998)
LATER_NAME(kCGColorSpaceDCIP3)
LATER_NAME(kCGColorSpaceDisplayP3_HLG)
LATER_NAME(kCGColorSpaceDisplayP3_PQ)
LATER_NAME(kCGColorSpaceExtendedITUR_2020)
LATER_NAME(kCGColorSpaceExtendedLinearITUR_2020)
LATER_NAME(kCGColorSpaceGenericCMYK)
LATER_NAME(kCGColorSpaceGenericGray)
LATER_NAME(kCGColorSpaceGenericLab)
LATER_NAME(kCGColorSpaceGenericRGB)
LATER_NAME(kCGColorSpaceGenericRGBLinear)
LATER_NAME(kCGColorSpaceGenericXYZ)
LATER_NAME(kCGColorSpaceITUR_2020)
LATER_NAME(kCGColorSpaceITUR_2100_HLG)
LATER_NAME(kCGColorSpaceITUR_2100_PQ)
LATER_NAME(kCGColorSpaceITUR_709)
LATER_NAME(kCGColorSpaceLinearITUR_2020)
LATER_NAME(kCGColorSpaceROMMRGB)

// Images, shadows and masks.
LATER_VOID(CGContextClipToMask, CGContextRef c, CGRect rect, CGImageRef mask)
LATER_VOID(CGContextDrawImage, CGContextRef c, CGRect rect, CGImageRef image)
LATER_VOID(CGContextDrawTiledImage, CGContextRef c, CGRect rect, CGImageRef image)
LATER_VOID(CGContextSetShadow, CGContextRef c, CGSize offset, CGFloat blur)

// Text.
LATER(CGAffineTransform, CGContextGetTextMatrix, CGContextRef c)
LATER(CGPoint, CGContextGetTextPosition, CGContextRef c)
LATER_VOID(CGContextSetTextMatrix, CGContextRef c, CGAffineTransform t)
LATER_VOID(CGContextSetTextPosition, CGContextRef c, CGFloat x, CGFloat y)

// Pages.
LATER_VOID(CGContextBeginPage, CGContextRef c, const CGRect *box)
LATER_VOID(CGContextEndPage, CGContextRef c)
LATER(CGContextRef, CGPDFContextCreate, CGDataConsumerRef consumer, const CGRect *box,
      CFDictionaryRef info)
LATER_VOID(CGPDFContextClose, CGContextRef c)
LATER_VOID(CGPDFContextBeginPage, CGContextRef c, CFDictionaryRef info)
LATER_VOID(CGPDFContextEndPage, CGContextRef c)
