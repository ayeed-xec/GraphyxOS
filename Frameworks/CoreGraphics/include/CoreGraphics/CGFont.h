/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGFONT_H
#define COREGRAPHICS_CGFONT_H

#include <CoreFoundation/CFArray.h>
#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFString.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGDataProvider.h>
#include <CoreGraphics/CGGeometry.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* A font without a size. */
typedef struct CF_BRIDGED_TYPE(id) CGFont *CGFontRef;

typedef unsigned short CGFontIndex;
typedef CGFontIndex CGGlyph;

static const CGFontIndex kCGFontIndexMax = (1 << 16) - 2;
/* Never a glyph. */
static const CGFontIndex kCGFontIndexInvalid = (1 << 16) - 1;
static const CGFontIndex kCGGlyphMax = (1 << 16) - 2;

/* The numbers are PostScript's FontType. */
typedef CF_ENUM(int32_t, CGFontPostScriptFormat) {
    kCGFontPostScriptFormatType1 = 1,
    kCGFontPostScriptFormatType3 = 3,
    kCGFontPostScriptFormatType42 = 42,
};

/* Keys of the dictionaries in CGFontCopyVariationAxes. */
CG_EXTERN CFStringRef const kCGFontVariationAxisName;
CG_EXTERN CFStringRef const kCGFontVariationAxisMinValue;
CG_EXTERN CFStringRef const kCGFontVariationAxisMaxValue;
CG_EXTERN CFStringRef const kCGFontVariationAxisDefaultValue;

CG_EXTERN CFTypeID CGFontGetTypeID(void);
CG_EXTERN CGFontRef _Nullable CGFontRetain(CGFontRef _Nullable font);
CG_EXTERN void CGFontRelease(CGFontRef _Nullable font);

CG_EXTERN CGFontRef _Nullable CGFontCreateWithDataProvider(CGDataProviderRef provider);
CG_EXTERN CGFontRef _Nullable CGFontCreateWithFontName(CFStringRef name);
CG_EXTERN CGFontRef _Nullable CGFontCreateCopyWithVariations(CGFontRef _Nullable font,
                                                             CFDictionaryRef _Nullable variations);
CG_EXTERN CGFontRef _Nullable CGFontCreateWithPlatformFont(void *_Nullable platformFontReference)
    API_DEPRECATED("use CGFontCreateWithFontName", macos(10.0, 10.6));

CG_EXTERN size_t CGFontGetNumberOfGlyphs(CGFontRef _Nullable font);
CG_EXTERN CFStringRef _Nullable CGFontCopyPostScriptName(CGFontRef _Nullable font);
CG_EXTERN CFStringRef _Nullable CGFontCopyFullName(CGFontRef _Nullable font);

/* All measures of a font are in its own units; this says how many make the font's size. */
CG_EXTERN int CGFontGetUnitsPerEm(CGFontRef _Nullable font);
CG_EXTERN int CGFontGetAscent(CGFontRef _Nullable font);
/* Below the baseline, so negative as a rule. */
CG_EXTERN int CGFontGetDescent(CGFontRef _Nullable font);
CG_EXTERN int CGFontGetLeading(CGFontRef _Nullable font);
CG_EXTERN int CGFontGetCapHeight(CGFontRef _Nullable font);
CG_EXTERN int CGFontGetXHeight(CGFontRef _Nullable font);
CG_EXTERN CGRect CGFontGetFontBBox(CGFontRef _Nullable font);
/* Degrees, counterclockwise from upright. */
CG_EXTERN CGFloat CGFontGetItalicAngle(CGFontRef _Nullable font);
CG_EXTERN CGFloat CGFontGetStemV(CGFontRef _Nullable font);

CG_EXTERN CFArrayRef _Nullable CGFontCopyVariationAxes(CGFontRef _Nullable font);
CG_EXTERN CFDictionaryRef _Nullable CGFontCopyVariations(CGFontRef _Nullable font);

CG_EXTERN bool CGFontGetGlyphAdvances(CGFontRef _Nullable font, const CGGlyph *glyphs, size_t count,
                                      int *advances);
CG_EXTERN bool CGFontGetGlyphBBoxes(CGFontRef _Nullable font, const CGGlyph *glyphs, size_t count,
                                    CGRect *bboxes);
CG_EXTERN CGGlyph CGFontGetGlyphWithGlyphName(CGFontRef _Nullable font, CFStringRef name);
CG_EXTERN CFStringRef _Nullable CGFontCopyGlyphNameForGlyph(CGFontRef _Nullable font,
                                                            CGGlyph glyph);

CG_EXTERN bool CGFontCanCreatePostScriptSubset(CGFontRef _Nullable font,
                                               CGFontPostScriptFormat format);
CG_EXTERN CFDataRef _Nullable CGFontCreatePostScriptSubset(
    CGFontRef _Nullable font, CFStringRef subsetName, CGFontPostScriptFormat format,
    const CGGlyph *_Nullable glyphs, size_t count, const CGGlyph encoding[_Nullable 256]);
CG_EXTERN CFDataRef _Nullable CGFontCreatePostScriptEncoding(CGFontRef _Nullable font,
                                                             const CGGlyph encoding[_Nullable 256]);

/* The tags are numbers stored as pointers, not objects. */
CG_EXTERN CFArrayRef _Nullable CGFontCopyTableTags(CGFontRef _Nullable font);
CG_EXTERN CFDataRef _Nullable CGFontCopyTableForTag(CGFontRef _Nullable font, uint32_t tag);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
