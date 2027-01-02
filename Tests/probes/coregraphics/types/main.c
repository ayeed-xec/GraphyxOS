// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks what the public CoreGraphics types look like from C: the size, alignment and
// field offsets of the plain structures, the values of the public enumerators and
// constants, what the CoreFoundation type of each object calls itself and describes
// itself as, when two objects are equal or the same object, what retain count a new
// object has, and what the simplest calls do with NULL.

#include "../cg.h"

#include <stddef.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

// NULL that the compiler cannot see through, for the calls that are asked with NULL.
static void *volatile nothing;

#define SIZE(type)                                                                                 \
    probe_note("layout", "case=%s size=%zu align=%zu signed=%d", #type, sizeof(type),              \
               _Alignof(type), !((type) - 1 > (type)0))
#define STRUCT(type)                                                                               \
    probe_note("layout", "case=%s size=%zu align=%zu", #type, sizeof(type), _Alignof(type))
#define FIELD(type, field)                                                                         \
    probe_note("layout", "case=%s.%s offset=%zu size=%zu", #type, #field, offsetof(type, field),   \
               sizeof(((type *)0)->field))

static void report_layout(void)
{
    STRUCT(CGPoint);
    FIELD(CGPoint, x);
    FIELD(CGPoint, y);
    STRUCT(CGSize);
    FIELD(CGSize, width);
    FIELD(CGSize, height);
    STRUCT(CGVector);
    FIELD(CGVector, dx);
    FIELD(CGVector, dy);
    STRUCT(CGRect);
    FIELD(CGRect, origin);
    FIELD(CGRect, size);
    STRUCT(CGAffineTransform);
    FIELD(CGAffineTransform, a);
    FIELD(CGAffineTransform, b);
    FIELD(CGAffineTransform, c);
    FIELD(CGAffineTransform, d);
    FIELD(CGAffineTransform, tx);
    FIELD(CGAffineTransform, ty);
    STRUCT(CGAffineTransformComponents);
    FIELD(CGAffineTransformComponents, scale);
    FIELD(CGAffineTransformComponents, horizontalShear);
    FIELD(CGAffineTransformComponents, rotation);
    FIELD(CGAffineTransformComponents, translation);
    STRUCT(CGPathElement);
    FIELD(CGPathElement, type);
    FIELD(CGPathElement, points);
    STRUCT(CGDataProviderSequentialCallbacks);
    FIELD(CGDataProviderSequentialCallbacks, version);
    FIELD(CGDataProviderSequentialCallbacks, getBytes);
    FIELD(CGDataProviderSequentialCallbacks, skipForward);
    FIELD(CGDataProviderSequentialCallbacks, rewind);
    FIELD(CGDataProviderSequentialCallbacks, releaseInfo);
    STRUCT(CGDataProviderDirectCallbacks);
    FIELD(CGDataProviderDirectCallbacks, version);
    FIELD(CGDataProviderDirectCallbacks, getBytePointer);
    FIELD(CGDataProviderDirectCallbacks, releaseBytePointer);
    FIELD(CGDataProviderDirectCallbacks, getBytesAtPosition);
    FIELD(CGDataProviderDirectCallbacks, releaseInfo);
    STRUCT(CGDataConsumerCallbacks);
    FIELD(CGDataConsumerCallbacks, putBytes);
    FIELD(CGDataConsumerCallbacks, releaseConsumer);
    STRUCT(CGFunctionCallbacks);
    FIELD(CGFunctionCallbacks, version);
    FIELD(CGFunctionCallbacks, evaluate);
    FIELD(CGFunctionCallbacks, releaseInfo);
    STRUCT(CGPatternCallbacks);
    FIELD(CGPatternCallbacks, version);
    FIELD(CGPatternCallbacks, drawPattern);
    FIELD(CGPatternCallbacks, releaseInfo);

    SIZE(CGFloat);
    SIZE(CGGlyph);
    SIZE(CGFontIndex);
    SIZE(CGBitmapInfo);
    SIZE(CGImageAlphaInfo);
    SIZE(CGBlendMode);
    SIZE(CGLineJoin);
    SIZE(CGLineCap);
    SIZE(CGPathDrawingMode);
    SIZE(CGTextDrawingMode);
    SIZE(CGInterpolationQuality);
    SIZE(CGColorRenderingIntent);
    SIZE(CGColorSpaceModel);
    SIZE(CGPathElementType);
    SIZE(CGRectEdge);
    SIZE(CGError);
    SIZE(CGDirectDisplayID);
    SIZE(CGWindowID);
    SIZE(CGWindowLevel);
    SIZE(CGEventType);
    SIZE(CGEventFlags);
    SIZE(CGKeyCode);
    SIZE(CGDisplayCount);
    SIZE(CGGradientDrawingOptions);
    SIZE(CGPatternTiling);
    SIZE(CGPDFBox);
    SIZE(CGPDFObjectType);
    SIZE(CGPDFDataFormat);
    SIZE(CGImageByteOrderInfo);
    SIZE(CGImagePixelFormatInfo);
}

#define VALUE(name) probe_note("enum", "case=%s value=%lld", #name, (long long)(name))

static void report_enums(void)
{
    char text[32];

    VALUE(kCGBlendModeNormal);
    VALUE(kCGBlendModeMultiply);
    VALUE(kCGBlendModeScreen);
    VALUE(kCGBlendModeOverlay);
    VALUE(kCGBlendModeDarken);
    VALUE(kCGBlendModeLighten);
    VALUE(kCGBlendModeColorDodge);
    VALUE(kCGBlendModeColorBurn);
    VALUE(kCGBlendModeSoftLight);
    VALUE(kCGBlendModeHardLight);
    VALUE(kCGBlendModeDifference);
    VALUE(kCGBlendModeExclusion);
    VALUE(kCGBlendModeHue);
    VALUE(kCGBlendModeSaturation);
    VALUE(kCGBlendModeColor);
    VALUE(kCGBlendModeLuminosity);
    VALUE(kCGBlendModeClear);
    VALUE(kCGBlendModeCopy);
    VALUE(kCGBlendModeSourceIn);
    VALUE(kCGBlendModeSourceOut);
    VALUE(kCGBlendModeSourceAtop);
    VALUE(kCGBlendModeDestinationOver);
    VALUE(kCGBlendModeDestinationIn);
    VALUE(kCGBlendModeDestinationOut);
    VALUE(kCGBlendModeDestinationAtop);
    VALUE(kCGBlendModeXOR);
    VALUE(kCGBlendModePlusDarker);
    VALUE(kCGBlendModePlusLighter);

    VALUE(kCGLineJoinMiter);
    VALUE(kCGLineJoinRound);
    VALUE(kCGLineJoinBevel);
    VALUE(kCGLineCapButt);
    VALUE(kCGLineCapRound);
    VALUE(kCGLineCapSquare);

    VALUE(kCGPathFill);
    VALUE(kCGPathEOFill);
    VALUE(kCGPathStroke);
    VALUE(kCGPathFillStroke);
    VALUE(kCGPathEOFillStroke);

    VALUE(kCGTextFill);
    VALUE(kCGTextStroke);
    VALUE(kCGTextFillStroke);
    VALUE(kCGTextInvisible);
    VALUE(kCGTextFillClip);
    VALUE(kCGTextStrokeClip);
    VALUE(kCGTextFillStrokeClip);
    VALUE(kCGTextClip);

    VALUE(kCGInterpolationDefault);
    VALUE(kCGInterpolationNone);
    VALUE(kCGInterpolationLow);
    VALUE(kCGInterpolationMedium);
    VALUE(kCGInterpolationHigh);

    VALUE(kCGRenderingIntentDefault);
    VALUE(kCGRenderingIntentAbsoluteColorimetric);
    VALUE(kCGRenderingIntentRelativeColorimetric);
    VALUE(kCGRenderingIntentPerceptual);
    VALUE(kCGRenderingIntentSaturation);

    VALUE(kCGColorSpaceModelUnknown);
    VALUE(kCGColorSpaceModelMonochrome);
    VALUE(kCGColorSpaceModelRGB);
    VALUE(kCGColorSpaceModelCMYK);
    VALUE(kCGColorSpaceModelLab);
    VALUE(kCGColorSpaceModelDeviceN);
    VALUE(kCGColorSpaceModelIndexed);
    VALUE(kCGColorSpaceModelPattern);
    VALUE(kCGColorSpaceModelXYZ);

    VALUE(kCGPathElementMoveToPoint);
    VALUE(kCGPathElementAddLineToPoint);
    VALUE(kCGPathElementAddQuadCurveToPoint);
    VALUE(kCGPathElementAddCurveToPoint);
    VALUE(kCGPathElementCloseSubpath);

    VALUE(CGRectMinXEdge);
    VALUE(CGRectMinYEdge);
    VALUE(CGRectMaxXEdge);
    VALUE(CGRectMaxYEdge);

    VALUE(kCGImageAlphaNone);
    VALUE(kCGImageAlphaPremultipliedLast);
    VALUE(kCGImageAlphaPremultipliedFirst);
    VALUE(kCGImageAlphaLast);
    VALUE(kCGImageAlphaFirst);
    VALUE(kCGImageAlphaNoneSkipLast);
    VALUE(kCGImageAlphaNoneSkipFirst);
    VALUE(kCGImageAlphaOnly);

    VALUE(kCGBitmapAlphaInfoMask);
    VALUE(kCGBitmapFloatInfoMask);
    VALUE(kCGBitmapFloatComponents);
    VALUE(kCGBitmapByteOrderMask);
    VALUE(kCGBitmapByteOrderDefault);
    VALUE(kCGBitmapByteOrder16Little);
    VALUE(kCGBitmapByteOrder32Little);
    VALUE(kCGBitmapByteOrder16Big);
    VALUE(kCGBitmapByteOrder32Big);
    VALUE(kCGBitmapByteOrder16Host);
    VALUE(kCGBitmapByteOrder32Host);

    VALUE(kCGImageByteOrderMask);
    VALUE(kCGImageByteOrderDefault);
    VALUE(kCGImageByteOrder16Little);
    VALUE(kCGImageByteOrder32Little);
    VALUE(kCGImageByteOrder16Big);
    VALUE(kCGImageByteOrder32Big);

    VALUE(kCGImagePixelFormatMask);
    VALUE(kCGImagePixelFormatPacked);
    VALUE(kCGImagePixelFormatRGB555);
    VALUE(kCGImagePixelFormatRGB565);
    VALUE(kCGImagePixelFormatRGB101010);
    VALUE(kCGImagePixelFormatRGBCIF10);

    VALUE(kCGGradientDrawsBeforeStartLocation);
    VALUE(kCGGradientDrawsAfterEndLocation);

    VALUE(kCGPatternTilingNoDistortion);
    VALUE(kCGPatternTilingConstantSpacingMinimalDistortion);
    VALUE(kCGPatternTilingConstantSpacing);

    VALUE(kCGPDFMediaBox);
    VALUE(kCGPDFCropBox);
    VALUE(kCGPDFBleedBox);
    VALUE(kCGPDFTrimBox);
    VALUE(kCGPDFArtBox);

    VALUE(kCGPDFObjectTypeNull);
    VALUE(kCGPDFObjectTypeBoolean);
    VALUE(kCGPDFObjectTypeInteger);
    VALUE(kCGPDFObjectTypeReal);
    VALUE(kCGPDFObjectTypeName);
    VALUE(kCGPDFObjectTypeString);
    VALUE(kCGPDFObjectTypeArray);
    VALUE(kCGPDFObjectTypeDictionary);
    VALUE(kCGPDFObjectTypeStream);

    VALUE(CGPDFDataFormatRaw);
    VALUE(CGPDFDataFormatJPEGEncoded);
    VALUE(CGPDFDataFormatJPEG2000);

    VALUE(kCGErrorSuccess);
    VALUE(kCGErrorFailure);
    VALUE(kCGErrorIllegalArgument);
    VALUE(kCGErrorInvalidConnection);
    VALUE(kCGErrorInvalidContext);
    VALUE(kCGErrorCannotComplete);
    VALUE(kCGErrorNotImplemented);
    VALUE(kCGErrorRangeCheck);
    VALUE(kCGErrorTypeCheck);
    VALUE(kCGErrorInvalidOperation);
    VALUE(kCGErrorNoneAvailable);

    VALUE(kCGFontPostScriptFormatType1);
    VALUE(kCGFontPostScriptFormatType3);
    VALUE(kCGFontPostScriptFormatType42);

    VALUE(kCGFontIndexMax);
    VALUE(kCGFontIndexInvalid);
    VALUE(kCGGlyphMax);

    VALUE(CGFLOAT_IS_DOUBLE);
    probe_note("enum", "case=CGFLOAT_MIN value=%s", cg_num(text, CGFLOAT_MIN));
    probe_note("enum", "case=CGFLOAT_MAX value=%s", cg_num(text, CGFLOAT_MAX));
    probe_note("enum", "case=CGFLOAT_EPSILON value=%s", cg_num(text, CGFLOAT_EPSILON));
}

// The value of a constant as numbers and as the bytes it occupies in memory.
static void constant(const char *name, const char *value, const void *bytes, size_t size)
{
    char hex[2 * sizeof(CGAffineTransform) + 1];

    probe_note("constant", "case=%s value=%s bytes=%s", name, value, cg_hex(hex, bytes, size));
}

static void report_constants(void)
{
    char text[256];
    CGPoint point = CGPointZero;
    CGSize size = CGSizeZero;
    CGRect zero = CGRectZero;
    CGRect null = CGRectNull;
    CGRect infinite = CGRectInfinite;
    CGAffineTransform identity = CGAffineTransformIdentity;

    constant("CGPointZero", cg_point(text, point), &point, sizeof(point));
    constant("CGSizeZero", cg_size(text, size), &size, sizeof(size));
    constant("CGRectZero", cg_rect(text, zero), &zero, sizeof(zero));
    constant("CGRectNull", cg_rect(text, null), &null, sizeof(null));
    constant("CGRectInfinite", cg_rect(text, infinite), &infinite, sizeof(infinite));
    constant("CGAffineTransformIdentity", cg_transform(text, identity), &identity,
             sizeof(identity));
}

static void report_type_ids(void)
{
    static const struct {
        const char *name;
        CFTypeID (*get)(void);
    } types[] = {
        {"CGColor", CGColorGetTypeID},
        {"CGColorSpace", CGColorSpaceGetTypeID},
        {"CGPath", CGPathGetTypeID},
        {"CGImage", CGImageGetTypeID},
        {"CGContext", CGContextGetTypeID},
        {"CGDataProvider", CGDataProviderGetTypeID},
        {"CGDataConsumer", CGDataConsumerGetTypeID},
        {"CGFont", CGFontGetTypeID},
        {"CGGradient", CGGradientGetTypeID},
        {"CGShading", CGShadingGetTypeID},
        {"CGFunction", CGFunctionGetTypeID},
        {"CGPattern", CGPatternGetTypeID},
        {"CGLayer", CGLayerGetTypeID},
        {"CGPDFDocument", CGPDFDocumentGetTypeID},
        {"CGPDFPage", CGPDFPageGetTypeID},
        {"CGColorConversionInfo", CGColorConversionInfoGetTypeID},
        {"CGDisplayMode", CGDisplayModeGetTypeID},
        {"CGEvent", CGEventGetTypeID},
        {"CGEventSource", CGEventSourceGetTypeID},
        {"CGPSConverter", CGPSConverterGetTypeID},
    };
    enum { count = sizeof(types) / sizeof(types[0]) };
    CFTypeID ids[count];
    unsigned distinct = 0;

    for (size_t i = 0; i < count; i++) {
        char text[256];
        CFTypeID again;
        CFStringRef description;
        bool seen = false;

        ids[i] = types[i].get();
        again = types[i].get();
        description = CFCopyTypeIDDescription(ids[i]);
        for (size_t j = 0; j < i; j++)
            seen |= ids[j] == ids[i];
        distinct += !seen;
        probe_note("type-id", "case=%s description=%s stable=%d zero=%d first-seen=%d",
                   types[i].name, cg_string(text, sizeof(text), description), again == ids[i],
                   ids[i] == 0, !seen);
        if (description != NULL)
            CFRelease(description);
    }
    probe_note("type-id", "case=all count=%d distinct=%u", (int)count, distinct);
}

static bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Prints what an object says about itself, with every address replaced, and cut after
// 480 bytes so that a line stays short; length is that of the whole text.
static void describe(const char *name, CFTypeRef object)
{
    enum { limit = 480 };
    char type[256];
    CFStringRef type_name;
    CFStringRef description;
    CFIndex room;
    char *raw;
    char *clean;
    size_t length = 0;
    size_t cut;

    if (object == NULL) {
        probe_note("description", "case=%s object=null", name);
        return;
    }
    type_name = CFCopyTypeIDDescription(CFGetTypeID(object));
    description = CFCopyDescription(object);
    if (description == NULL) {
        probe_note("description", "case=%s type=%s text=(null)", name,
                   cg_string(type, sizeof(type), type_name));
        if (type_name != NULL)
            CFRelease(type_name);
        return;
    }
    room =
        CFStringGetMaximumSizeForEncoding(CFStringGetLength(description), kCFStringEncodingUTF8) +
        1;
    raw = malloc((size_t)room);
    clean = malloc(3 * (size_t)room + 16);
    must(raw != NULL && clean != NULL, "malloc description");
    if (!CFStringGetCString(description, raw, room, kCFStringEncodingUTF8))
        raw[0] = '\0';
    for (const char *p = raw; *p != '\0';) {
        if (p[0] == '0' && p[1] == 'x' && is_hex(p[2])) {
            p += 2;
            while (is_hex(*p))
                p++;
            memcpy(clean + length, "0xADDRESS", 9);
            length += 9;
        }
        else {
            clean[length++] = *p++;
        }
    }
    clean[length] = '\0';
    cut = length > limit ? limit : length;
    while (cut > 0 && cut < length && ((unsigned char)clean[cut] & 0xc0) == 0x80)
        cut--;
    clean[cut] = '\0';
    probe_note("description", "case=%s type=%s length=%zu cut=%d text=%s", name,
               cg_string(type, sizeof(type), type_name), length, cut < length, clean);
    free(raw);
    free(clean);
    CFRelease(description);
    if (type_name != NULL)
        CFRelease(type_name);
}

static void evaluate(void *info, const CGFloat *in, CGFloat *out)
{
    (void)info;
    for (int i = 0; i < 4; i++)
        out[i] = in[0];
}

static void draw_pattern(void *info, CGContextRef context)
{
    (void)info;
    CGContextFillRect(context, CGRectMake(0, 0, 1, 1));
}

static const uint8_t pixel[4] = {0x40, 0x80, 0xc0, 0xff};

static CGImageRef image_make(CGColorSpaceRef space, CGDataProviderRef provider)
{
    return CGImageCreate(1, 1, 8, 32, 4, space,
                         (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big,
                         provider, NULL, false, kCGRenderingIntentDefault);
}

static CGMutablePathRef path_make(void)
{
    CGMutablePathRef path = CGPathCreateMutable();

    must(path != NULL, "path");
    CGPathAddRect(path, NULL, CGRectMake(1, 2, 3, 4));
    return path;
}

static void report_descriptions(void)
{
    static const CGFloat components[8] = {0.25, 0.5, 0.75, 1, 1, 0.5, 0.25, 0.5};
    static const CGFloat locations[2] = {0, 1};
    static const CGFloat domain[2] = {0, 1};
    static const CGFloat range[8] = {0, 1, 0, 1, 0, 1, 0, 1};
    static const CGFunctionCallbacks function_callbacks = {0, evaluate, NULL};
    static const CGPatternCallbacks pattern_callbacks = {0, draw_pattern, NULL};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef wide = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    CGColorRef color;
    CGMutablePathRef path = path_make();
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixel, sizeof(pixel), NULL);
    CGImageRef image;
    struct cg_canvas canvas = cg_canvas_rgba(1, 1);
    CGGradientRef gradient;
    CGFunctionRef function;
    CGShadingRef shading = NULL;
    CGPatternRef pattern;
    CGLayerRef layer;
    CGColorConversionInfoRef conversion;

    must(space != NULL, "sRGB");
    color = CGColorCreate(space, components);
    image = image_make(space, provider);
    gradient = CGGradientCreateWithColorComponents(space, components, locations, 2);
    function = CGFunctionCreate(NULL, 1, domain, 4, range, &function_callbacks);
    if (function != NULL)
        shading = CGShadingCreateAxial(space, CGPointMake(0, 0), CGPointMake(1, 0), function, false,
                                       false);
    pattern = CGPatternCreate(NULL, CGRectMake(0, 0, 2, 2), CGAffineTransformIdentity, 2, 2,
                              kCGPatternTilingConstantSpacing, true, &pattern_callbacks);
    layer = CGLayerCreateWithContext(canvas.context, CGSizeMake(1, 1), NULL);
    conversion = CGColorConversionInfoCreate(space, wide);

    describe("color-srgb", color);
    describe("colorspace-srgb", space);
    describe("path-mutable-rect", path);
    describe("image-1x1", image);
    describe("bitmap-context", canvas.context);
    describe("data-provider-4-bytes", provider);
    describe("gradient-two-colors", gradient);
    describe("function", function);
    describe("shading-axial", shading);
    describe("pattern", pattern);
    describe("layer", layer);
    describe("color-conversion-info", conversion);

    if (conversion != NULL)
        CFRelease(conversion);
    CGLayerRelease(layer);
    CGPatternRelease(pattern);
    CGShadingRelease(shading);
    CGFunctionRelease(function);
    CGGradientRelease(gradient);
    cg_canvas_free(&canvas);
    CGImageRelease(image);
    CGDataProviderRelease(provider);
    CGPathRelease(path);
    CGColorRelease(color);
    CGColorSpaceRelease(wide);
    CGColorSpaceRelease(space);
}

static void pair(const char *name, CFTypeRef a, CFTypeRef b)
{
    if (a == NULL || b == NULL) {
        probe_note("equal-hash", "case=%s made=0", name);
        return;
    }
    probe_note("equal-hash", "case=%s equal=%d hash-equal=%d pointer=%s", name, CFEqual(a, b),
               CFHash(a) == CFHash(b), a == b ? "same" : "different");
}

static void report_equality(void)
{
    static const CGFloat opaque[4] = {0.25, 0.5, 0.75, 1};
    static const CGFloat faint[4] = {0.25, 0.5, 0.75, 0.5};
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef srgb_again = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef device = CGColorSpaceCreateDeviceRGB();
    CGColorSpaceRef device_again = CGColorSpaceCreateDeviceRGB();
    CGColorRef first;
    CGColorRef second;
    CGColorRef other_alpha;
    CGColorRef copy;
    CGColorRef in_device;
    CGColorRef black = CGColorGetConstantColor(kCGColorBlack);
    CGColorRef black_again = CGColorGetConstantColor(kCGColorBlack);
    CGMutablePathRef path = path_make();
    CGMutablePathRef path_again = path_make();
    CGMutablePathRef path_other = path_make();
    CGPathRef path_copy = CGPathCreateCopy(path);
    CGPathRef path_copy_again = CGPathCreateCopy(path_copy);
    CGMutablePathRef path_mutable_copy = CGPathCreateMutableCopy(path);
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixel, sizeof(pixel), NULL);
    CGImageRef image;
    CGImageRef image_again;
    CGImageRef image_copy;

    must(srgb != NULL && device != NULL, "color spaces");
    first = CGColorCreate(srgb, opaque);
    second = CGColorCreate(srgb, opaque);
    other_alpha = CGColorCreate(srgb, faint);
    copy = CGColorCreateCopy(first);
    in_device = CGColorCreate(device, opaque);
    CGPathAddLineToPoint(path_other, NULL, 9, 9);
    image = image_make(srgb, provider);
    image_again = image_make(srgb, provider);
    image_copy = image != NULL ? CGImageCreateCopy(image) : NULL;

    pair("color-same-components", first, second);
    pair("color-different-alpha", first, other_alpha);
    pair("color-and-copy", first, copy);
    pair("color-srgb-and-device-rgb", first, in_device);
    pair("color-constant-black-twice", black, black_again);
    pair("colorspace-srgb-twice", srgb, srgb_again);
    pair("colorspace-device-rgb-twice", device, device_again);
    pair("colorspace-device-rgb-and-srgb", device, srgb);
    pair("path-built-twice", path, path_again);
    pair("path-and-longer-path", path, path_other);
    pair("path-and-copy", path, path_copy);
    pair("path-copy-of-copy", path_copy, path_copy_again);
    pair("path-and-mutable-copy", path, path_mutable_copy);
    pair("image-same-provider-twice", image, image_again);
    pair("image-and-copy", image, image_copy);

    probe_note("equal-hash", "case=typed-color-same-components equal=%d",
               CGColorEqualToColor(first, second));
    probe_note("equal-hash", "case=typed-color-different-alpha equal=%d",
               CGColorEqualToColor(first, other_alpha));
    probe_note("equal-hash", "case=typed-color-srgb-and-device-rgb equal=%d",
               CGColorEqualToColor(first, in_device));
    probe_note("equal-hash", "case=typed-path-built-twice equal=%d",
               CGPathEqualToPath(path, path_again));
    probe_note("equal-hash", "case=typed-path-and-longer-path equal=%d",
               CGPathEqualToPath(path, path_other));
    probe_note("equal-hash", "case=typed-path-and-copy equal=%d",
               CGPathEqualToPath(path, path_copy));

    CGImageRelease(image_copy);
    CGImageRelease(image_again);
    CGImageRelease(image);
    CGDataProviderRelease(provider);
    CGPathRelease(path_mutable_copy);
    CGPathRelease(path_copy_again);
    CGPathRelease(path_copy);
    CGPathRelease(path_other);
    CGPathRelease(path_again);
    CGPathRelease(path);
    CGColorRelease(in_device);
    CGColorRelease(copy);
    CGColorRelease(other_alpha);
    CGColorRelease(second);
    CGColorRelease(first);
    CGColorSpaceRelease(device_again);
    CGColorSpaceRelease(device);
    CGColorSpaceRelease(srgb_again);
    CGColorSpaceRelease(srgb);
}

static void retain(const char *name, CFTypeRef object)
{
    if (object == NULL)
        probe_note("retain", "case=%s object=null", name);
    else
        probe_note("retain", "case=%s count=%ld", name, (long)CFGetRetainCount(object));
}

static void report_retain(void)
{
    static const CGFloat components[4] = {0.125, 0.375, 0.625, 0.875};
    CGColorSpaceRef named = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef device;
    CGColorRef color;
    CGMutablePathRef path;
    CGPathRef path_copy;
    CGDataProviderRef provider;
    CGImageRef image;
    struct cg_canvas canvas;

    must(named != NULL, "sRGB");
    retain("colorspace-named-new", named);
    device = CGColorSpaceCreateDeviceRGB();
    retain("colorspace-device-new", device);
    retain("colorspace-named-after-device-made", named);

    color = CGColorCreate(named, components);
    retain("color-new", color);
    retain("colorspace-named-after-color-made", named);

    path = path_make();
    retain("path-mutable-new", path);
    path_copy = CGPathCreateCopy(path);
    retain("path-copy-new", path_copy);
    retain("path-mutable-after-copy", path);

    provider = CGDataProviderCreateWithData(NULL, pixel, sizeof(pixel), NULL);
    retain("provider-new", provider);
    image = image_make(named, provider);
    retain("image-new", image);
    retain("provider-after-image-made", provider);
    retain("colorspace-named-after-image-made", named);

    canvas = cg_canvas_rgba(1, 1);
    retain("context-new", canvas.context);
    retain("colorspace-named-after-context-made", named);
    retain("color-before-set-fill", color);
    CGContextSetFillColorWithColor(canvas.context, color);
    retain("color-after-set-fill", color);
    CGContextSetStrokeColorWithColor(canvas.context, color);
    retain("color-after-set-stroke", color);
    CGContextSaveGState(canvas.context);
    retain("color-after-save-gstate", color);
    CGContextRestoreGState(canvas.context);
    retain("color-after-restore-gstate", color);
    CGContextAddPath(canvas.context, path);
    retain("path-mutable-after-add-to-context", path);
    cg_canvas_free(&canvas);
    retain("color-after-context-released", color);

    CGImageRelease(image);
    retain("provider-after-image-released", provider);
    CGColorRelease(color);
    retain("colorspace-named-after-color-released", named);
    CGDataProviderRelease(provider);
    CGPathRelease(path_copy);
    CGPathRelease(path);
    CGColorSpaceRelease(device);
    CGColorSpaceRelease(named);
}

#define NULL_VOID(function, type)                                                                  \
    static void null_##function(void)                                                              \
    {                                                                                              \
        type object = nothing;                                                                     \
        function(object);                                                                          \
        probe_note("null", "case=" #function " result=returned");                                  \
    }
#define NULL_COUNT(function, type)                                                                 \
    static void null_##function(void)                                                              \
    {                                                                                              \
        type object = nothing;                                                                     \
        probe_note("null", "case=" #function " result=%llu",                                       \
                   (unsigned long long)function(object));                                          \
    }

NULL_VOID(CGColorRelease, CGColorRef)
NULL_VOID(CGColorSpaceRelease, CGColorSpaceRef)
NULL_VOID(CGPathRelease, CGPathRef)
NULL_VOID(CGImageRelease, CGImageRef)
NULL_VOID(CGContextRelease, CGContextRef)
NULL_VOID(CGDataProviderRelease, CGDataProviderRef)
NULL_VOID(CGGradientRelease, CGGradientRef)
NULL_VOID(CGContextSaveGState, CGContextRef)
NULL_COUNT(CGColorGetNumberOfComponents, CGColorRef)
NULL_COUNT(CGPathIsEmpty, CGPathRef)
NULL_COUNT(CGImageGetWidth, CGImageRef)
NULL_COUNT(CGColorSpaceGetNumberOfComponents, CGColorSpaceRef)

static void null_CGColorRetain(void)
{
    CGColorRef color = nothing;

    probe_note("null", "case=CGColorRetain result=%s",
               CGColorRetain(color) == NULL ? "null" : "non-null");
}

static void null_CGColorGetAlpha(void)
{
    char text[32];
    CGColorRef color = nothing;

    probe_note("null", "case=CGColorGetAlpha result=%s", cg_num(text, CGColorGetAlpha(color)));
}

static void null_CGColorGetComponents(void)
{
    CGColorRef color = nothing;

    probe_note("null", "case=CGColorGetComponents result=%s",
               CGColorGetComponents(color) == NULL ? "null" : "non-null");
}

static void null_CGPathGetBoundingBox(void)
{
    char text[256];
    CGPathRef path = nothing;

    probe_note("null", "case=CGPathGetBoundingBox result=%s",
               cg_rect(text, CGPathGetBoundingBox(path)));
}

static void null_CGContextFillRect(void)
{
    CGContextRef context = nothing;

    CGContextFillRect(context, CGRectMake(0, 0, 1, 1));
    probe_note("null", "case=CGContextFillRect result=returned");
}

static void null_CGColorEqualToColor(void)
{
    CGColorRef first = nothing;
    CGColorRef second = nothing;

    probe_note("null", "case=CGColorEqualToColor result=%d", CGColorEqualToColor(first, second));
}

static void null_CGPathEqualToPath(void)
{
    CGPathRef first = nothing;
    CGPathRef second = nothing;

    probe_note("null", "case=CGPathEqualToPath result=%d", CGPathEqualToPath(first, second));
}

#define NULL_CASE(function)                                                                        \
    {                                                                                              \
        #function, null_##function                                                                 \
    }

static void report_null(void)
{
    static const struct {
        const char *name;
        void (*body)(void);
    } cases[] = {
        NULL_CASE(CGColorRelease),
        NULL_CASE(CGColorRetain),
        NULL_CASE(CGColorSpaceRelease),
        NULL_CASE(CGPathRelease),
        NULL_CASE(CGImageRelease),
        NULL_CASE(CGContextRelease),
        NULL_CASE(CGDataProviderRelease),
        NULL_CASE(CGGradientRelease),
        NULL_CASE(CGColorGetAlpha),
        NULL_CASE(CGColorGetNumberOfComponents),
        NULL_CASE(CGColorGetComponents),
        NULL_CASE(CGPathIsEmpty),
        NULL_CASE(CGPathGetBoundingBox),
        NULL_CASE(CGImageGetWidth),
        NULL_CASE(CGContextSaveGState),
        NULL_CASE(CGContextFillRect),
        NULL_CASE(CGColorSpaceGetNumberOfComponents),
        NULL_CASE(CGColorEqualToColor),
        NULL_CASE(CGPathEqualToPath),
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        cg_child("null", cases[i].name, cases[i].body);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    report_layout();
    report_enums();
    report_constants();
    report_type_ids();
    report_descriptions();
    report_equality();
    report_retain();
    report_null();
    return 0;
}

#pragma clang diagnostic pop
