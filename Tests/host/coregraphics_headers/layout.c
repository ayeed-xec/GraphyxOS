// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The layouts of claim 9 of Docs/spec/CoreGraphics.md, the field orders that Apple's documentation
// shows in the initializers of the callback structures, and the values of the enumerators. The
// compiler checks all of it; nothing here runs.

#include <CoreGraphics/CoreGraphics.h>

#define SIZE(type, size, align)                                                                    \
    _Static_assert(sizeof(type) == (size) && _Alignof(type) == (align), #type)
#define FIELD(type, field, offset)                                                                 \
    _Static_assert(__builtin_offsetof(type, field) == (offset), #type "." #field)
#define VALUE(name, value) _Static_assert((long long)(name) == (value), #name)
#define SIGNED32(type) _Static_assert(sizeof(type) == 4 && (type) - 1 < (type)0, #type)
#define UNSIGNED32(type) _Static_assert(sizeof(type) == 4 && (type) - 1 > (type)0, #type)

SIZE(CGFloat, 8, 8);
SIZE(CGPoint, 16, 8);
FIELD(CGPoint, x, 0);
FIELD(CGPoint, y, 8);
SIZE(CGSize, 16, 8);
FIELD(CGSize, width, 0);
FIELD(CGSize, height, 8);
SIZE(CGVector, 16, 8);
FIELD(CGVector, dx, 0);
FIELD(CGVector, dy, 8);
SIZE(CGRect, 32, 8);
FIELD(CGRect, origin, 0);
FIELD(CGRect, size, 16);
SIZE(CGAffineTransform, 48, 8);
FIELD(CGAffineTransform, a, 0);
FIELD(CGAffineTransform, b, 8);
FIELD(CGAffineTransform, c, 16);
FIELD(CGAffineTransform, d, 24);
FIELD(CGAffineTransform, tx, 32);
FIELD(CGAffineTransform, ty, 40);
SIZE(CGAffineTransformComponents, 48, 8);
FIELD(CGAffineTransformComponents, scale, 0);
FIELD(CGAffineTransformComponents, horizontalShear, 16);
FIELD(CGAffineTransformComponents, rotation, 24);
FIELD(CGAffineTransformComponents, translation, 32);

SIZE(CGPathElement, 16, 8);
FIELD(CGPathElement, type, 0);
FIELD(CGPathElement, points, 8);
SIZE(CGDataProviderSequentialCallbacks, 40, 8);
FIELD(CGDataProviderSequentialCallbacks, version, 0);
FIELD(CGDataProviderSequentialCallbacks, getBytes, 8);
FIELD(CGDataProviderSequentialCallbacks, skipForward, 16);
FIELD(CGDataProviderSequentialCallbacks, rewind, 24);
FIELD(CGDataProviderSequentialCallbacks, releaseInfo, 32);
SIZE(CGDataProviderDirectCallbacks, 40, 8);
FIELD(CGDataProviderDirectCallbacks, version, 0);
FIELD(CGDataProviderDirectCallbacks, getBytePointer, 8);
FIELD(CGDataProviderDirectCallbacks, releaseBytePointer, 16);
FIELD(CGDataProviderDirectCallbacks, getBytesAtPosition, 24);
FIELD(CGDataProviderDirectCallbacks, releaseInfo, 32);
SIZE(CGDataConsumerCallbacks, 16, 8);
FIELD(CGDataConsumerCallbacks, putBytes, 0);
FIELD(CGDataConsumerCallbacks, releaseConsumer, 8);
SIZE(CGFunctionCallbacks, 24, 8);
FIELD(CGFunctionCallbacks, version, 0);
FIELD(CGFunctionCallbacks, evaluate, 8);
FIELD(CGFunctionCallbacks, releaseInfo, 16);
SIZE(CGPatternCallbacks, 24, 8);
FIELD(CGPatternCallbacks, version, 0);
FIELD(CGPatternCallbacks, drawPattern, 8);
FIELD(CGPatternCallbacks, releaseInfo, 16);
SIZE(CGPSConverterCallbacks, 64, 8);
FIELD(CGPSConverterCallbacks, version, 0);
FIELD(CGPSConverterCallbacks, beginDocument, 8);
FIELD(CGPSConverterCallbacks, endDocument, 16);
FIELD(CGPSConverterCallbacks, beginPage, 24);
FIELD(CGPSConverterCallbacks, endPage, 32);
FIELD(CGPSConverterCallbacks, noteProgress, 40);
FIELD(CGPSConverterCallbacks, noteMessage, 48);
FIELD(CGPSConverterCallbacks, releaseInfo, 56);
SIZE(CGColorBufferFormat, 32, 8);
FIELD(CGColorBufferFormat, version, 0);
FIELD(CGColorBufferFormat, bitmapInfo, 4);
FIELD(CGColorBufferFormat, bitsPerComponent, 8);
FIELD(CGColorBufferFormat, bitsPerPixel, 16);
FIELD(CGColorBufferFormat, bytesPerRow, 24);
SIZE(CGColorDataFormat, 56, 8);
FIELD(CGColorDataFormat, version, 0);
FIELD(CGColorDataFormat, colorspace_info, 8);
FIELD(CGColorDataFormat, bitmap_info, 16);
FIELD(CGColorDataFormat, bits_per_component, 24);
FIELD(CGColorDataFormat, bytes_per_row, 32);
FIELD(CGColorDataFormat, intent, 40);
FIELD(CGColorDataFormat, decode, 48);
SIZE(CGContentInfo, 16, 4);
FIELD(CGContentInfo, deepestImageComponent, 0);
FIELD(CGContentInfo, contentColorModels, 4);
FIELD(CGContentInfo, hasWideGamut, 8);
FIELD(CGContentInfo, hasTransparency, 9);
FIELD(CGContentInfo, largestContentHeadroom, 12);

SIZE(CGGlyph, 2, 2);
SIZE(CGFontIndex, 2, 2);
SIZE(CGPDFBoolean, 1, 1);
SIZE(CGPDFInteger, 8, 8);
SIZE(CGPDFReal, 8, 8);

SIGNED32(CGError);
UNSIGNED32(CGRectEdge);
SIGNED32(CGColorRenderingIntent);
SIGNED32(CGColorSpaceModel);
UNSIGNED32(CGColorConversionInfoTransformType);
UNSIGNED32(CGToneMapping);
SIGNED32(CGLineJoin);
SIGNED32(CGLineCap);
SIGNED32(CGPathElementType);
UNSIGNED32(CGImageAlphaInfo);
UNSIGNED32(CGImageByteOrderInfo);
UNSIGNED32(CGImagePixelFormatInfo);
UNSIGNED32(CGBitmapInfo);
SIGNED32(CGPatternTiling);
UNSIGNED32(CGGradientDrawingOptions);
SIGNED32(CGFontPostScriptFormat);
SIGNED32(CGPDFObjectType);
SIGNED32(CGPDFDataFormat);
UNSIGNED32(CGPDFAccessPermissions);
SIGNED32(CGPDFBox);
SIGNED32(CGPDFTagType);
SIGNED32(CGPathDrawingMode);
SIGNED32(CGTextDrawingMode);
SIGNED32(CGTextEncoding);
SIGNED32(CGInterpolationQuality);
SIGNED32(CGBlendMode);
UNSIGNED32(CGColorModel);
UNSIGNED32(CGComponent);
UNSIGNED32(CGBitmapLayout);

VALUE(CGFLOAT_IS_DOUBLE, 1);
_Static_assert(CGFLOAT_MIN == 2.2250738585072014e-308, "CGFLOAT_MIN");
_Static_assert(CGFLOAT_MAX == 1.7976931348623157e+308, "CGFLOAT_MAX");
_Static_assert(CGFLOAT_EPSILON == 1.0 / (1LL << 52), "CGFLOAT_EPSILON");

VALUE(kCGErrorSuccess, 0);
VALUE(kCGErrorFailure, 1000);
VALUE(kCGErrorIllegalArgument, 1001);
VALUE(kCGErrorInvalidConnection, 1002);
VALUE(kCGErrorInvalidContext, 1003);
VALUE(kCGErrorCannotComplete, 1004);
VALUE(kCGErrorNotImplemented, 1006);
VALUE(kCGErrorRangeCheck, 1007);
VALUE(kCGErrorTypeCheck, 1008);
VALUE(kCGErrorInvalidOperation, 1010);
VALUE(kCGErrorNoneAvailable, 1011);

VALUE(CGRectMinXEdge, 0);
VALUE(CGRectMinYEdge, 1);
VALUE(CGRectMaxXEdge, 2);
VALUE(CGRectMaxYEdge, 3);

VALUE(kCGRenderingIntentDefault, 0);
VALUE(kCGRenderingIntentAbsoluteColorimetric, 1);
VALUE(kCGRenderingIntentRelativeColorimetric, 2);
VALUE(kCGRenderingIntentPerceptual, 3);
VALUE(kCGRenderingIntentSaturation, 4);

VALUE(kCGColorSpaceModelUnknown, -1);
VALUE(kCGColorSpaceModelMonochrome, 0);
VALUE(kCGColorSpaceModelRGB, 1);
VALUE(kCGColorSpaceModelCMYK, 2);
VALUE(kCGColorSpaceModelLab, 3);
VALUE(kCGColorSpaceModelDeviceN, 4);
VALUE(kCGColorSpaceModelIndexed, 5);
VALUE(kCGColorSpaceModelPattern, 6);
VALUE(kCGColorSpaceModelXYZ, 7);

VALUE(kCGLineJoinMiter, 0);
VALUE(kCGLineJoinRound, 1);
VALUE(kCGLineJoinBevel, 2);
VALUE(kCGLineCapButt, 0);
VALUE(kCGLineCapRound, 1);
VALUE(kCGLineCapSquare, 2);

VALUE(kCGPathElementMoveToPoint, 0);
VALUE(kCGPathElementAddLineToPoint, 1);
VALUE(kCGPathElementAddQuadCurveToPoint, 2);
VALUE(kCGPathElementAddCurveToPoint, 3);
VALUE(kCGPathElementCloseSubpath, 4);

VALUE(kCGImageAlphaNone, 0);
VALUE(kCGImageAlphaPremultipliedLast, 1);
VALUE(kCGImageAlphaPremultipliedFirst, 2);
VALUE(kCGImageAlphaLast, 3);
VALUE(kCGImageAlphaFirst, 4);
VALUE(kCGImageAlphaNoneSkipLast, 5);
VALUE(kCGImageAlphaNoneSkipFirst, 6);
VALUE(kCGImageAlphaOnly, 7);

VALUE(kCGImageByteOrderMask, 0x7000);
VALUE(kCGImageByteOrderDefault, 0);
VALUE(kCGImageByteOrder16Little, 0x1000);
VALUE(kCGImageByteOrder32Little, 0x2000);
VALUE(kCGImageByteOrder16Big, 0x3000);
VALUE(kCGImageByteOrder32Big, 0x4000);
VALUE(kCGImageByteOrder16Host, 0x1000);
VALUE(kCGImageByteOrder32Host, 0x2000);
VALUE(kCGImagePixelFormatMask, 0xF0000);
VALUE(kCGImagePixelFormatPacked, 0);
VALUE(kCGImagePixelFormatRGB555, 0x10000);
VALUE(kCGImagePixelFormatRGB565, 0x20000);
VALUE(kCGImagePixelFormatRGB101010, 0x30000);
VALUE(kCGImagePixelFormatRGBCIF10, 0x40000);

VALUE(kCGBitmapAlphaInfoMask, 0x1F);
VALUE(kCGBitmapFloatInfoMask, 0xF00);
VALUE(kCGBitmapFloatComponents, 0x100);
VALUE(kCGBitmapByteOrderMask, 0x7000);
VALUE(kCGBitmapByteOrderDefault, 0);
VALUE(kCGBitmapByteOrder16Little, 0x1000);
VALUE(kCGBitmapByteOrder32Little, 0x2000);
VALUE(kCGBitmapByteOrder16Big, 0x3000);
VALUE(kCGBitmapByteOrder32Big, 0x4000);

VALUE(kCGPatternTilingNoDistortion, 0);
VALUE(kCGPatternTilingConstantSpacingMinimalDistortion, 1);
VALUE(kCGPatternTilingConstantSpacing, 2);

VALUE(kCGGradientDrawsBeforeStartLocation, 1);
VALUE(kCGGradientDrawsAfterEndLocation, 2);

VALUE(kCGFontPostScriptFormatType1, 1);
VALUE(kCGFontPostScriptFormatType3, 3);
VALUE(kCGFontPostScriptFormatType42, 42);

VALUE(kCGPDFObjectTypeNull, 1);
VALUE(kCGPDFObjectTypeBoolean, 2);
VALUE(kCGPDFObjectTypeInteger, 3);
VALUE(kCGPDFObjectTypeReal, 4);
VALUE(kCGPDFObjectTypeName, 5);
VALUE(kCGPDFObjectTypeString, 6);
VALUE(kCGPDFObjectTypeArray, 7);
VALUE(kCGPDFObjectTypeDictionary, 8);
VALUE(kCGPDFObjectTypeStream, 9);

VALUE(CGPDFDataFormatRaw, 0);
VALUE(CGPDFDataFormatJPEGEncoded, 1);
VALUE(CGPDFDataFormatJPEG2000, 2);

VALUE(kCGPDFMediaBox, 0);
VALUE(kCGPDFCropBox, 1);
VALUE(kCGPDFBleedBox, 2);
VALUE(kCGPDFTrimBox, 3);
VALUE(kCGPDFArtBox, 4);

VALUE(kCGPathFill, 0);
VALUE(kCGPathEOFill, 1);
VALUE(kCGPathStroke, 2);
VALUE(kCGPathFillStroke, 3);
VALUE(kCGPathEOFillStroke, 4);

VALUE(kCGTextFill, 0);
VALUE(kCGTextStroke, 1);
VALUE(kCGTextFillStroke, 2);
VALUE(kCGTextInvisible, 3);
VALUE(kCGTextFillClip, 4);
VALUE(kCGTextStrokeClip, 5);
VALUE(kCGTextFillStrokeClip, 6);
VALUE(kCGTextClip, 7);

VALUE(kCGEncodingFontSpecific, 0);
VALUE(kCGEncodingMacRoman, 1);

VALUE(kCGInterpolationDefault, 0);
VALUE(kCGInterpolationNone, 1);
VALUE(kCGInterpolationLow, 2);
VALUE(kCGInterpolationHigh, 3);
VALUE(kCGInterpolationMedium, 4);

VALUE(kCGBlendModeNormal, 0);
VALUE(kCGBlendModeMultiply, 1);
VALUE(kCGBlendModeScreen, 2);
VALUE(kCGBlendModeOverlay, 3);
VALUE(kCGBlendModeDarken, 4);
VALUE(kCGBlendModeLighten, 5);
VALUE(kCGBlendModeColorDodge, 6);
VALUE(kCGBlendModeColorBurn, 7);
VALUE(kCGBlendModeSoftLight, 8);
VALUE(kCGBlendModeHardLight, 9);
VALUE(kCGBlendModeDifference, 10);
VALUE(kCGBlendModeExclusion, 11);
VALUE(kCGBlendModeHue, 12);
VALUE(kCGBlendModeSaturation, 13);
VALUE(kCGBlendModeColor, 14);
VALUE(kCGBlendModeLuminosity, 15);
VALUE(kCGBlendModeClear, 16);
VALUE(kCGBlendModeCopy, 17);
VALUE(kCGBlendModeSourceIn, 18);
VALUE(kCGBlendModeSourceOut, 19);
VALUE(kCGBlendModeSourceAtop, 20);
VALUE(kCGBlendModeDestinationOver, 21);
VALUE(kCGBlendModeDestinationIn, 22);
VALUE(kCGBlendModeDestinationOut, 23);
VALUE(kCGBlendModeDestinationAtop, 24);
VALUE(kCGBlendModeXOR, 25);
VALUE(kCGBlendModePlusDarker, 26);
VALUE(kCGBlendModePlusLighter, 27);
