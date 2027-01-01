/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGCOLORSPACE_H
#define COREGRAPHICS_CGCOLORSPACE_H

#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFPropertyList.h>
#include <CoreFoundation/CFString.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGDataProvider.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

typedef struct CF_BRIDGED_TYPE(id) CGColorSpace *CGColorSpaceRef;

/* ColorSync's. */
typedef const struct CF_BRIDGED_TYPE(id) ColorSyncProfile *ColorSyncProfileRef;

/* What happens to a colour that the destination cannot show. */
typedef CF_ENUM(int32_t, CGColorRenderingIntent) {
    kCGRenderingIntentDefault = 0,
    kCGRenderingIntentAbsoluteColorimetric = 1,
    kCGRenderingIntentRelativeColorimetric = 2,
    kCGRenderingIntentPerceptual = 3,
    kCGRenderingIntentSaturation = 4,
};

typedef CF_ENUM(int32_t, CGColorSpaceModel) {
    kCGColorSpaceModelUnknown = -1,
    kCGColorSpaceModelMonochrome = 0,
    kCGColorSpaceModelRGB = 1,
    kCGColorSpaceModelCMYK = 2,
    kCGColorSpaceModelLab = 3,
    kCGColorSpaceModelDeviceN = 4,
    kCGColorSpaceModelIndexed = 5,
    kCGColorSpaceModelPattern = 6,
    kCGColorSpaceModelXYZ = 7,
};

/* Names for CGColorSpaceCreateWithName. An "extended" space keeps values outside 0 to 1, a
 * "linear" one has no transfer function (claim 43). First the grey ones. */
CG_EXTERN CFStringRef const kCGColorSpaceGenericGray;
CG_EXTERN CFStringRef const kCGColorSpaceGenericGrayGamma2_2;
CG_EXTERN CFStringRef const kCGColorSpaceLinearGray API_AVAILABLE(macos(10.12));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedGray API_AVAILABLE(macos(10.12));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedLinearGray API_AVAILABLE(macos(10.12));

CG_EXTERN CFStringRef const kCGColorSpaceSRGB;
CG_EXTERN CFStringRef const kCGColorSpaceLinearSRGB API_AVAILABLE(macos(10.12));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedSRGB API_AVAILABLE(macos(10.12));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedLinearSRGB API_AVAILABLE(macos(10.12));

CG_EXTERN CFStringRef const kCGColorSpaceDisplayP3 API_AVAILABLE(macos(10.11.2));
CG_EXTERN CFStringRef const kCGColorSpaceLinearDisplayP3 API_AVAILABLE(macos(12.0));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedDisplayP3 API_AVAILABLE(macos(11.0));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedLinearDisplayP3 API_AVAILABLE(macos(10.14.3));
CG_EXTERN CFStringRef const kCGColorSpaceDisplayP3_PQ API_AVAILABLE(macos(10.15.4));
CG_EXTERN CFStringRef const kCGColorSpaceDisplayP3_HLG API_AVAILABLE(macos(10.14.6));
CG_EXTERN CFStringRef const kCGColorSpaceDCIP3 API_AVAILABLE(macos(10.11));

CG_EXTERN CFStringRef const kCGColorSpaceITUR_709 API_AVAILABLE(macos(10.11));
CG_EXTERN CFStringRef const kCGColorSpaceITUR_709_PQ API_AVAILABLE(macos(12.0));
CG_EXTERN CFStringRef const kCGColorSpaceITUR_709_HLG API_AVAILABLE(macos(12.0));
CG_EXTERN CFStringRef const kCGColorSpaceCoreMedia709 API_AVAILABLE(macos(15.0));
CG_EXTERN CFStringRef const kCGColorSpaceITUR_2020 API_AVAILABLE(macos(10.11));
CG_EXTERN CFStringRef const kCGColorSpaceITUR_2020_sRGBGamma API_AVAILABLE(macos(12.0));
CG_EXTERN CFStringRef const kCGColorSpaceLinearITUR_2020 API_AVAILABLE(macos(12.0));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedITUR_2020 API_AVAILABLE(macos(11.0));
CG_EXTERN CFStringRef const kCGColorSpaceExtendedLinearITUR_2020 API_AVAILABLE(macos(10.14.3));
CG_EXTERN CFStringRef const kCGColorSpaceITUR_2100_PQ API_AVAILABLE(macos(11.0));
CG_EXTERN CFStringRef const kCGColorSpaceITUR_2100_HLG API_AVAILABLE(macos(11.0));

CG_EXTERN CFStringRef const kCGColorSpaceGenericRGB;
CG_EXTERN CFStringRef const kCGColorSpaceGenericRGBLinear;
CG_EXTERN CFStringRef const kCGColorSpaceAdobeRGB1998;
CG_EXTERN CFStringRef const kCGColorSpaceROMMRGB API_AVAILABLE(macos(10.11));
CG_EXTERN CFStringRef const kCGColorSpaceACESCGLinear API_AVAILABLE(macos(10.11));

CG_EXTERN CFStringRef const kCGColorSpaceGenericCMYK;
CG_EXTERN CFStringRef const kCGColorSpaceGenericXYZ API_AVAILABLE(macos(10.11));
CG_EXTERN CFStringRef const kCGColorSpaceGenericLab API_AVAILABLE(macos(10.13));

CG_EXTERN CFTypeID CGColorSpaceGetTypeID(void);
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceRetain(CGColorSpaceRef _Nullable space);
CG_EXTERN void CGColorSpaceRelease(CGColorSpaceRef _Nullable space);

CG_EXTERN CGColorSpaceRef CGColorSpaceCreateDeviceGray(void);
CG_EXTERN CGColorSpaceRef CGColorSpaceCreateDeviceRGB(void);
CG_EXTERN CGColorSpaceRef CGColorSpaceCreateDeviceCMYK(void);
/* NULL for a name that is not one of the constants above. */
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateWithName(CFStringRef name);

/* From a definition. White and black points are CIE XYZ. */
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateCalibratedGray(
    const CGFloat whitePoint[_Nonnull 3], const CGFloat blackPoint[_Nullable 3], CGFloat gamma);
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateCalibratedRGB(
    const CGFloat whitePoint[_Nonnull 3], const CGFloat blackPoint[_Nullable 3],
    const CGFloat gamma[_Nullable 3], const CGFloat matrix[_Nullable 9]);
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateLab(const CGFloat whitePoint[_Nonnull 3],
                                                          const CGFloat blackPoint[_Nullable 3],
                                                          const CGFloat range[_Nullable 4]);
/* From an ICC profile. */
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateICCBased(size_t nComponents,
                                                               const CGFloat *_Nullable range,
                                                               CGDataProviderRef profile,
                                                               CGColorSpaceRef _Nullable alternate);
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateWithICCData(CFTypeRef data)
    API_AVAILABLE(macos(10.12));
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateWithICCProfile(CFDataRef data)
    API_DEPRECATED("use CGColorSpaceCreateWithICCData", macos(10.5, 10.13));
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateWithColorSyncProfile(
    ColorSyncProfileRef _Nullable profile, CFDictionaryRef _Nullable options)
    API_AVAILABLE(macos(12.0));
/* `colorTable` holds lastIndex + 1 colours, one byte for each component of `baseSpace`. */
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateIndexed(CGColorSpaceRef baseSpace,
                                                              size_t lastIndex,
                                                              const unsigned char *colorTable);
/* With no base space the pattern brings its own colours. */
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreatePattern(CGColorSpaceRef _Nullable baseSpace);
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateWithPropertyList(CFPropertyListRef plist)
    API_AVAILABLE(macos(10.12));
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateWithPlatformColorSpace(const void *ref)
    API_DEPRECATED("use CGColorSpaceCreateWithColorSyncProfile", macos(10.0, 12.0));

/* Another form of the same space. */
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateLinearized(CGColorSpaceRef space)
    API_AVAILABLE(macos(11.0));
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateExtended(CGColorSpaceRef space)
    API_AVAILABLE(macos(11.0));
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceCreateExtendedLinearized(CGColorSpaceRef space)
    API_AVAILABLE(macos(11.0));
CG_EXTERN CGColorSpaceRef CGColorSpaceCreateCopyWithStandardRange(CGColorSpaceRef space)
    API_AVAILABLE(macos(13.0));

CG_EXTERN CFStringRef _Nullable CGColorSpaceGetName(CGColorSpaceRef _Nullable space)
    API_AVAILABLE(macos(10.13));
CG_EXTERN CFStringRef _Nullable CGColorSpaceCopyName(CGColorSpaceRef _Nullable space);
CG_EXTERN CGColorSpaceModel CGColorSpaceGetModel(CGColorSpaceRef _Nullable space);
/* Alpha is not counted. */
CG_EXTERN size_t CGColorSpaceGetNumberOfComponents(CGColorSpaceRef _Nullable space);
/* For a pattern or an indexed space. */
CG_EXTERN CGColorSpaceRef _Nullable CGColorSpaceGetBaseColorSpace(CGColorSpaceRef _Nullable space);
CG_EXTERN size_t CGColorSpaceGetColorTableCount(CGColorSpaceRef _Nullable space);
CG_EXTERN void CGColorSpaceGetColorTable(CGColorSpaceRef _Nullable space, uint8_t *_Nullable table);

/* The bytes are a profile that we write from the space's definition (claim 48). */
CG_EXTERN CFDataRef _Nullable CGColorSpaceCopyICCData(CGColorSpaceRef _Nullable space)
    API_AVAILABLE(macos(10.12));
CG_EXTERN CFDataRef _Nullable CGColorSpaceCopyICCProfile(CGColorSpaceRef _Nullable space)
    API_DEPRECATED("use CGColorSpaceCopyICCData", macos(10.5, 10.13));
CG_EXTERN CFPropertyListRef _Nullable CGColorSpaceCopyPropertyList(CGColorSpaceRef _Nullable space)
    API_AVAILABLE(macos(10.12));

CG_EXTERN bool CGColorSpaceIsWideGamutRGB(CGColorSpaceRef _Nullable space)
    API_AVAILABLE(macos(10.12));
CG_EXTERN bool CGColorSpaceUsesExtendedRange(CGColorSpaceRef space) API_AVAILABLE(macos(10.12));
CG_EXTERN bool CGColorSpaceSupportsOutput(CGColorSpaceRef _Nullable space)
    API_AVAILABLE(macos(10.12));
CG_EXTERN bool CGColorSpaceIsHDR(CGColorSpaceRef _Nullable space) API_AVAILABLE(macos(10.15));
CG_EXTERN bool CGColorSpaceIsPQBased(CGColorSpaceRef space) API_AVAILABLE(macos(12.0));
CG_EXTERN bool CGColorSpaceIsHLGBased(CGColorSpaceRef space) API_AVAILABLE(macos(12.0));
CG_EXTERN bool CGColorSpaceUsesITUR_2100TF(CGColorSpaceRef space) API_AVAILABLE(macos(11.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
