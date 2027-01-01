/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGCONTEXT_H
#define COREGRAPHICS_CGCONTEXT_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreGraphics/CGAffineTransform.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGColor.h>
#include <CoreGraphics/CGColorSpace.h>
#include <CoreGraphics/CGFont.h>
#include <CoreGraphics/CGGeometry.h>
#include <CoreGraphics/CGGradient.h>
#include <CoreGraphics/CGImage.h>
#include <CoreGraphics/CGPDFDocument.h>
#include <CoreGraphics/CGPath.h>
#include <CoreGraphics/CGPattern.h>
#include <CoreGraphics/CGShading.h>
#include <CoreGraphics/CGToneMapping.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* Somewhere to draw, and the state that drawing uses. One thread at a time (claim 16). */
typedef struct CF_BRIDGED_TYPE(id) CGContext *CGContextRef;

typedef CF_ENUM(int32_t, CGPathDrawingMode) {
    kCGPathFill = 0,
    kCGPathEOFill = 1,
    kCGPathStroke = 2,
    kCGPathFillStroke = 3,
    kCGPathEOFillStroke = 4,
};

typedef CF_ENUM(int32_t, CGTextDrawingMode) {
    kCGTextFill = 0,
    kCGTextStroke = 1,
    kCGTextFillStroke = 2,
    kCGTextInvisible = 3,
    kCGTextFillClip = 4,
    kCGTextStrokeClip = 5,
    kCGTextFillStrokeClip = 6,
    kCGTextClip = 7,
};

/* For CGContextSelectFont only. */
typedef CF_ENUM(int32_t, CGTextEncoding) {
    kCGEncodingFontSpecific = 0,
    kCGEncodingMacRoman = 1,
};

/* The values are not in the order of quality: medium is above high. */
typedef CF_ENUM(int32_t, CGInterpolationQuality) {
    kCGInterpolationDefault = 0,
    kCGInterpolationNone = 1,
    kCGInterpolationLow = 2,
    kCGInterpolationMedium = 4,
    kCGInterpolationHigh = 3,
};

/* The blend modes of PDF, then the operators of Porter and Duff and two sums (claims 69, 70). */
typedef CF_ENUM(int32_t, CGBlendMode) {
    kCGBlendModeNormal = 0,
    kCGBlendModeMultiply = 1,
    kCGBlendModeScreen = 2,
    kCGBlendModeOverlay = 3,
    kCGBlendModeDarken = 4,
    kCGBlendModeLighten = 5,
    kCGBlendModeColorDodge = 6,
    kCGBlendModeColorBurn = 7,
    kCGBlendModeSoftLight = 8,
    kCGBlendModeHardLight = 9,
    kCGBlendModeDifference = 10,
    kCGBlendModeExclusion = 11,
    kCGBlendModeHue = 12,
    kCGBlendModeSaturation = 13,
    kCGBlendModeColor = 14,
    kCGBlendModeLuminosity = 15,

    kCGBlendModeClear = 16,
    kCGBlendModeCopy = 17,
    kCGBlendModeSourceIn = 18,
    kCGBlendModeSourceOut = 19,
    kCGBlendModeSourceAtop = 20,
    kCGBlendModeDestinationOver = 21,
    kCGBlendModeDestinationIn = 22,
    kCGBlendModeDestinationOut = 23,
    kCGBlendModeDestinationAtop = 24,
    kCGBlendModeXOR = 25,
    kCGBlendModePlusDarker = 26,
    kCGBlendModePlusLighter = 27,
};

CG_EXTERN CFTypeID CGContextGetTypeID(void);
CG_EXTERN CGContextRef _Nullable CGContextRetain(CGContextRef _Nullable c);
CG_EXTERN void CGContextRelease(CGContextRef _Nullable c);

/* The current path and the text matrix are not part of the state (claims 55 and 56). */
CG_EXTERN void CGContextSaveGState(CGContextRef _Nullable c);
CG_EXTERN void CGContextRestoreGState(CGContextRef _Nullable c);

CG_EXTERN void CGContextScaleCTM(CGContextRef _Nullable c, CGFloat sx, CGFloat sy);
CG_EXTERN void CGContextTranslateCTM(CGContextRef _Nullable c, CGFloat tx, CGFloat ty);
CG_EXTERN void CGContextRotateCTM(CGContextRef _Nullable c, CGFloat angle);
CG_EXTERN void CGContextConcatCTM(CGContextRef _Nullable c, CGAffineTransform transform);
CG_EXTERN CGAffineTransform CGContextGetCTM(CGContextRef _Nullable c);

CG_EXTERN void CGContextSetLineWidth(CGContextRef _Nullable c, CGFloat width);
CG_EXTERN void CGContextSetLineCap(CGContextRef _Nullable c, CGLineCap cap);
CG_EXTERN void CGContextSetLineJoin(CGContextRef _Nullable c, CGLineJoin join);
CG_EXTERN void CGContextSetMiterLimit(CGContextRef _Nullable c, CGFloat limit);
/* A count of 0 is a solid line. */
CG_EXTERN void CGContextSetLineDash(CGContextRef _Nullable c, CGFloat phase,
                                    const CGFloat *_Nullable lengths, size_t count);
CG_EXTERN void CGContextSetFlatness(CGContextRef _Nullable c, CGFloat flatness);
CG_EXTERN void CGContextSetAlpha(CGContextRef _Nullable c, CGFloat alpha);
CG_EXTERN void CGContextSetBlendMode(CGContextRef _Nullable c, CGBlendMode mode);

/* The current path. Painting it or clipping to it empties it (claim 57). */
CG_EXTERN void CGContextBeginPath(CGContextRef _Nullable c);
CG_EXTERN void CGContextMoveToPoint(CGContextRef _Nullable c, CGFloat x, CGFloat y);
CG_EXTERN void CGContextAddLineToPoint(CGContextRef _Nullable c, CGFloat x, CGFloat y);
CG_EXTERN void CGContextAddCurveToPoint(CGContextRef _Nullable c, CGFloat cp1x, CGFloat cp1y,
                                        CGFloat cp2x, CGFloat cp2y, CGFloat x, CGFloat y);
CG_EXTERN void CGContextAddQuadCurveToPoint(CGContextRef _Nullable c, CGFloat cpx, CGFloat cpy,
                                            CGFloat x, CGFloat y);
CG_EXTERN void CGContextClosePath(CGContextRef _Nullable c);
CG_EXTERN void CGContextAddRect(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN void CGContextAddRects(CGContextRef _Nullable c, const CGRect *_Nullable rects,
                                 size_t count);
CG_EXTERN void CGContextAddLines(CGContextRef _Nullable c, const CGPoint *_Nullable points,
                                 size_t count);
CG_EXTERN void CGContextAddEllipseInRect(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN void CGContextAddArc(CGContextRef _Nullable c, CGFloat x, CGFloat y, CGFloat radius,
                               CGFloat startAngle, CGFloat endAngle, int clockwise);
CG_EXTERN void CGContextAddArcToPoint(CGContextRef _Nullable c, CGFloat x1, CGFloat y1, CGFloat x2,
                                      CGFloat y2, CGFloat radius);
CG_EXTERN void CGContextAddPath(CGContextRef _Nullable c, CGPathRef _Nullable path);
/* The outline of what stroking would paint. */
CG_EXTERN void CGContextReplacePathWithStrokedPath(CGContextRef _Nullable c);
CG_EXTERN bool CGContextIsPathEmpty(CGContextRef _Nullable c);
CG_EXTERN CGPoint CGContextGetPathCurrentPoint(CGContextRef _Nullable c);
CG_EXTERN CGRect CGContextGetPathBoundingBox(CGContextRef _Nullable c);
CG_EXTERN CGPathRef _Nullable CGContextCopyPath(CGContextRef _Nullable c);
CG_EXTERN bool CGContextPathContainsPoint(CGContextRef _Nullable c, CGPoint point,
                                          CGPathDrawingMode mode);

/* "EO" is the even-odd rule, the others use the winding rule (claim 61). */
CG_EXTERN void CGContextDrawPath(CGContextRef _Nullable c, CGPathDrawingMode mode);
CG_EXTERN void CGContextFillPath(CGContextRef _Nullable c);
CG_EXTERN void CGContextEOFillPath(CGContextRef _Nullable c);
CG_EXTERN void CGContextStrokePath(CGContextRef _Nullable c);

CG_EXTERN void CGContextFillRect(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN void CGContextFillRects(CGContextRef _Nullable c, const CGRect *_Nullable rects,
                                  size_t count);
CG_EXTERN void CGContextStrokeRect(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN void CGContextStrokeRectWithWidth(CGContextRef _Nullable c, CGRect rect, CGFloat width);
/* Clears inside the clip, whatever the colour and blend mode are (claim 63). */
CG_EXTERN void CGContextClearRect(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN void CGContextFillEllipseInRect(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN void CGContextStrokeEllipseInRect(CGContextRef _Nullable c, CGRect rect);
/* A line for each two points. */
CG_EXTERN void CGContextStrokeLineSegments(CGContextRef _Nullable c,
                                           const CGPoint *_Nullable points, size_t count);

/* A clip only gets smaller, until the state is restored or the clip reset (claim 66). */
CG_EXTERN void CGContextClip(CGContextRef _Nullable c);
CG_EXTERN void CGContextEOClip(CGContextRef _Nullable c);
CG_EXTERN void CGContextClipToRect(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN void CGContextClipToRects(CGContextRef _Nullable c, const CGRect *rects, size_t count);
CG_EXTERN void CGContextClipToMask(CGContextRef _Nullable c, CGRect rect,
                                   CGImageRef _Nullable mask);
CG_EXTERN void CGContextResetClip(CGContextRef _Nullable c);
CG_EXTERN CGRect CGContextGetClipBoundingBox(CGContextRef _Nullable c);

CG_EXTERN void CGContextSetFillColorWithColor(CGContextRef _Nullable c, CGColorRef color);
CG_EXTERN void CGContextSetStrokeColorWithColor(CGContextRef _Nullable c, CGColorRef color);
/* A space first, and then components in it with an alpha at the end. */
CG_EXTERN void CGContextSetFillColorSpace(CGContextRef _Nullable c, CGColorSpaceRef space);
CG_EXTERN void CGContextSetStrokeColorSpace(CGContextRef _Nullable c, CGColorSpaceRef space);
CG_EXTERN void CGContextSetFillColor(CGContextRef _Nullable c, const CGFloat *components);
CG_EXTERN void CGContextSetStrokeColor(CGContextRef _Nullable c, const CGFloat *components);
CG_EXTERN void CGContextSetFillPattern(CGContextRef _Nullable c, CGPatternRef pattern,
                                       const CGFloat *components);
CG_EXTERN void CGContextSetStrokePattern(CGContextRef _Nullable c, CGPatternRef pattern,
                                         const CGFloat *components);
/* In base space: the matrix does not move it. */
CG_EXTERN void CGContextSetPatternPhase(CGContextRef _Nullable c, CGSize phase);

/* These set the device space too. */
CG_EXTERN void CGContextSetGrayFillColor(CGContextRef _Nullable c, CGFloat gray, CGFloat alpha);
CG_EXTERN void CGContextSetGrayStrokeColor(CGContextRef _Nullable c, CGFloat gray, CGFloat alpha);
CG_EXTERN void CGContextSetRGBFillColor(CGContextRef _Nullable c, CGFloat red, CGFloat green,
                                        CGFloat blue, CGFloat alpha);
CG_EXTERN void CGContextSetRGBStrokeColor(CGContextRef _Nullable c, CGFloat red, CGFloat green,
                                          CGFloat blue, CGFloat alpha);
CG_EXTERN void CGContextSetCMYKFillColor(CGContextRef _Nullable c, CGFloat cyan, CGFloat magenta,
                                         CGFloat yellow, CGFloat black, CGFloat alpha);
CG_EXTERN void CGContextSetCMYKStrokeColor(CGContextRef _Nullable c, CGFloat cyan, CGFloat magenta,
                                           CGFloat yellow, CGFloat black, CGFloat alpha);
CG_EXTERN void CGContextSetRenderingIntent(CGContextRef _Nullable c, CGColorRenderingIntent intent);

/* Scales the image into `rect`, upright when y points up (claim 73). */
CG_EXTERN void CGContextDrawImage(CGContextRef _Nullable c, CGRect rect,
                                  CGImageRef _Nullable image);
/* `rect` is one tile. */
CG_EXTERN void CGContextDrawTiledImage(CGContextRef _Nullable c, CGRect rect,
                                       CGImageRef _Nullable image);
CG_EXTERN void CGContextSetInterpolationQuality(CGContextRef _Nullable c,
                                                CGInterpolationQuality quality);
CG_EXTERN CGInterpolationQuality CGContextGetInterpolationQuality(CGContextRef _Nullable c);

CG_EXTERN void CGContextDrawLinearGradient(CGContextRef _Nullable c, CGGradientRef gradient,
                                           CGPoint startPoint, CGPoint endPoint,
                                           CGGradientDrawingOptions options);
CG_EXTERN void CGContextDrawRadialGradient(CGContextRef _Nullable c, CGGradientRef gradient,
                                           CGPoint startCenter, CGFloat startRadius,
                                           CGPoint endCenter, CGFloat endRadius,
                                           CGGradientDrawingOptions options);
/* `angle` is where the first colour starts, in radians. */
CG_EXTERN void CGContextDrawConicGradient(CGContextRef c, CGGradientRef _Nullable gradient,
                                          CGPoint center, CGFloat angle) API_AVAILABLE(macos(14.0));
/* Fills the whole clip. */
CG_EXTERN void CGContextDrawShading(CGContextRef _Nullable c, CGShadingRef shading);

/* The offset is in base space: the matrix does not change it. No colour is no shadow. */
CG_EXTERN void CGContextSetShadowWithColor(CGContextRef _Nullable c, CGSize offset, CGFloat blur,
                                           CGColorRef _Nullable color);
CG_EXTERN void CGContextSetShadow(CGContextRef _Nullable c, CGSize offset, CGFloat blur);

/* What is drawn until the end is painted as one thing, with the alpha, blend mode and shadow that
 * were set at the beginning. */
CG_EXTERN void CGContextBeginTransparencyLayer(CGContextRef _Nullable c,
                                               CFDictionaryRef _Nullable auxiliaryInfo);
CG_EXTERN void CGContextBeginTransparencyLayerWithRect(CGContextRef _Nullable c, CGRect rect,
                                                       CFDictionaryRef _Nullable auxInfo);
CG_EXTERN void CGContextEndTransparencyLayer(CGContextRef _Nullable c);

/* Glyphs go to the text position, through the text matrix and then the context's. */
CG_EXTERN void CGContextSetFont(CGContextRef _Nullable c, CGFontRef font);
CG_EXTERN void CGContextSetFontSize(CGContextRef _Nullable c, CGFloat size);
CG_EXTERN void CGContextSetTextMatrix(CGContextRef _Nullable c, CGAffineTransform t);
CG_EXTERN CGAffineTransform CGContextGetTextMatrix(CGContextRef _Nullable c);
CG_EXTERN void CGContextSetTextPosition(CGContextRef _Nullable c, CGFloat x, CGFloat y);
CG_EXTERN CGPoint CGContextGetTextPosition(CGContextRef _Nullable c);
CG_EXTERN void CGContextSetTextDrawingMode(CGContextRef _Nullable c, CGTextDrawingMode mode);
CG_EXTERN void CGContextSetCharacterSpacing(CGContextRef _Nullable c, CGFloat spacing);
CG_EXTERN void CGContextShowGlyphsAtPositions(CGContextRef _Nullable c,
                                              const CGGlyph *_Nullable glyphs,
                                              const CGPoint *_Nullable positions, size_t count);

/* "Allows" is for the context and not part of the state; both have to be true. */
CG_EXTERN void CGContextSetAllowsAntialiasing(CGContextRef _Nullable c, bool allowsAntialiasing);
CG_EXTERN void CGContextSetShouldAntialias(CGContextRef _Nullable c, bool shouldAntialias);
CG_EXTERN void CGContextSetAllowsFontSmoothing(CGContextRef _Nullable c, bool allowsFontSmoothing);
CG_EXTERN void CGContextSetShouldSmoothFonts(CGContextRef _Nullable c, bool shouldSmoothFonts);
CG_EXTERN void CGContextSetAllowsFontSubpixelPositioning(CGContextRef _Nullable c,
                                                         bool allowsFontSubpixelPositioning);
CG_EXTERN void CGContextSetShouldSubpixelPositionFonts(CGContextRef _Nullable c,
                                                       bool shouldSubpixelPositionFonts);
CG_EXTERN void CGContextSetAllowsFontSubpixelQuantization(CGContextRef _Nullable c,
                                                          bool allowsFontSubpixelQuantization);
CG_EXTERN void CGContextSetShouldSubpixelQuantizeFonts(CGContextRef _Nullable c,
                                                       bool shouldSubpixelQuantizeFonts);

CG_EXTERN void CGContextSelectFont(CGContextRef _Nullable c, const char *name, CGFloat size,
                                   CGTextEncoding textEncoding)
    API_DEPRECATED("use Core Text", macos(10.0, 10.9));
CG_EXTERN void CGContextShowText(CGContextRef _Nullable c, const char *string, size_t length)
    API_DEPRECATED("use Core Text", macos(10.0, 10.9));
CG_EXTERN void CGContextShowTextAtPoint(CGContextRef _Nullable c, CGFloat x, CGFloat y,
                                        const char *string, size_t length)
    API_DEPRECATED("use Core Text", macos(10.0, 10.9));
CG_EXTERN void CGContextShowGlyphs(CGContextRef _Nullable c, const CGGlyph *_Nullable g,
                                   size_t count)
    API_DEPRECATED("use CGContextShowGlyphsAtPositions", macos(10.0, 10.9));
CG_EXTERN void CGContextShowGlyphsAtPoint(CGContextRef _Nullable c, CGFloat x, CGFloat y,
                                          const CGGlyph *_Nullable glyphs, size_t count)
    API_DEPRECATED("use CGContextShowGlyphsAtPositions", macos(10.0, 10.9));
CG_EXTERN void CGContextShowGlyphsWithAdvances(CGContextRef _Nullable c,
                                               const CGGlyph *_Nullable glyphs,
                                               const CGSize *_Nullable advances, size_t count)
    API_DEPRECATED("use CGContextShowGlyphsAtPositions", macos(10.3, 10.9));

CG_EXTERN void CGContextDrawPDFPage(CGContextRef _Nullable c, CGPDFPageRef page);
CG_EXTERN void CGContextDrawPDFDocument(CGContextRef _Nullable c, CGRect rect,
                                        CGPDFDocumentRef _Nullable document, int page)
    API_DEPRECATED("use CGContextDrawPDFPage", macos(10.0, 10.5));
/* A NULL box is the context's own. */
CG_EXTERN void CGContextBeginPage(CGContextRef _Nullable c, const CGRect *_Nullable mediaBox);
CG_EXTERN void CGContextEndPage(CGContextRef _Nullable c);

CG_EXTERN void CGContextFlush(CGContextRef _Nullable c);
CG_EXTERN void CGContextSynchronize(CGContextRef _Nullable c);

CG_EXTERN CGAffineTransform CGContextGetUserSpaceToDeviceSpaceTransform(CGContextRef _Nullable c);
CG_EXTERN CGPoint CGContextConvertPointToDeviceSpace(CGContextRef _Nullable c, CGPoint point);
CG_EXTERN CGPoint CGContextConvertPointToUserSpace(CGContextRef _Nullable c, CGPoint point);
CG_EXTERN CGSize CGContextConvertSizeToDeviceSpace(CGContextRef _Nullable c, CGSize size);
CG_EXTERN CGSize CGContextConvertSizeToUserSpace(CGContextRef _Nullable c, CGSize size);
CG_EXTERN CGRect CGContextConvertRectToDeviceSpace(CGContextRef _Nullable c, CGRect rect);
CG_EXTERN CGRect CGContextConvertRectToUserSpace(CGContextRef _Nullable c, CGRect rect);

/* How much brighter than white the destination can be, as a factor, and how pictures that are
 * brighter still are fitted to it. */
CG_EXTERN bool CGContextSetEDRTargetHeadroom(CGContextRef _Nullable c, float headroom)
    API_AVAILABLE(macos(15.0));
CG_EXTERN float CGContextGetEDRTargetHeadroom(CGContextRef c) API_AVAILABLE(macos(15.0));
CG_EXTERN bool CGContextDrawImageApplyingToneMapping(CGContextRef _Nullable c, CGRect r,
                                                     CGImageRef _Nullable image,
                                                     CGToneMapping method,
                                                     CFDictionaryRef _Nullable options)
    API_AVAILABLE(macos(15.0));

/* CGContentToneMappingInfo is incomplete for now, and C++ warns about a function with C linkage
 * that returns one. */
#if defined(__cplusplus) && defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreturn-type-c-linkage"
#endif
CG_EXTERN CGContentToneMappingInfo CGContextGetContentToneMappingInfo(CGContextRef _Nullable c)
    API_AVAILABLE(macos(26.0));
#if defined(__cplusplus) && defined(__clang__)
#pragma clang diagnostic pop
#endif
CG_EXTERN void CGContextSetContentToneMappingInfo(CGContextRef _Nullable c,
                                                  CGContentToneMappingInfo info)
    API_AVAILABLE(macos(26.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
