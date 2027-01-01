// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Images: a description of pixels that a data provider holds. Claims 72 to 75 of
// Docs/spec/CoreGraphics.md. Drawing them is phase 5.

#include <math.h>
#include <string.h>

#include "objects.h"

// The largest width and height; rows and sizes computed from them cannot overflow a size_t.
enum { IMAGE_MAX_SIZE = 1 << 30 };

struct CGImage {
    CFRuntimeBase base;
    size_t width, height;
    size_t bits_per_component, bits_per_pixel, bytes_per_row;
    bool is_mask, should_interpolate;
    CGBitmapInfo bitmap_info;
    CGColorRenderingIntent intent;
    CGColorSpaceRef space; // NULL for a mask
    CGDataProviderRef provider;
    size_t component_count; // without alpha
    bool has_decode, has_masking_colors;
    CGFloat decode[2 * COLOR_MAX_COMPONENTS];
    CGFloat masking_colors[2 * COLOR_MAX_COMPONENTS];
    CGImageRef mask;  // coverage, or NULL
    CGRect mask_area; // the part of the mask that lies over the image, in 0 .. 1
};

static void image_finalize(CFTypeRef cf)
{
    const struct CGImage *image = cf;

    CGColorSpaceRelease(image->space);
    CGDataProviderRelease(image->provider);
    CGImageRelease(image->mask);
}

static CFStringRef image_describe(CFTypeRef cf)
{
    const struct CGImage *image = cf;

    return CFStringCreateWithFormat(NULL, NULL, CFSTR("<CGImage %p> (%s%lu x %lu, %lu bits)"), cf,
                                    image->is_mask ? "mask, " : "", (unsigned long)image->width,
                                    (unsigned long)image->height,
                                    (unsigned long)image->bits_per_pixel);
}

static const CFRuntimeClass image_class = {
    .className = "CGImage",
    .finalize = image_finalize,
    .copyDebugDesc = image_describe,
};

static CFTypeID image_type;
static pthread_once_t image_once = PTHREAD_ONCE_INIT;

static void image_register(void)
{
    image_type = _CFRuntimeRegisterClass(&image_class);
}

CFTypeID CGImageGetTypeID(void)
{
    pthread_once(&image_once, image_register);
    return image_type;
}

CGImageRef CGImageRetain(CGImageRef image)
{
    if (image != NULL)
        CFRetain(image);
    return image;
}

void CGImageRelease(CGImageRef image)
{
    if (image != NULL)
        CFRelease(image);
}

// ---- making ----

// The bits that the components and alpha of one pixel need. 0 when there is no such format.
static size_t bits_needed(size_t components, size_t bits_per_component, CGBitmapInfo info)
{
    CGImageAlphaInfo alpha = (CGImageAlphaInfo)(info & kCGBitmapAlphaInfoMask);

    switch (bits_per_component) {
    case 1:
    case 2:
    case 4:
    case 5:
    case 8:
    case 10:
    case 16:
    case 32:
        break;
    default:
        return 0;
    }
    if ((info & kCGBitmapFloatComponents) != 0 && bits_per_component < 16)
        return 0;
    switch (alpha) {
    case kCGImageAlphaNone:
        return components * bits_per_component;
    case kCGImageAlphaPremultipliedLast:
    case kCGImageAlphaPremultipliedFirst:
    case kCGImageAlphaLast:
    case kCGImageAlphaFirst:
        return (components + 1) * bits_per_component;
    case kCGImageAlphaNoneSkipLast:
    case kCGImageAlphaNoneSkipFirst:
        return components * bits_per_component + 1; // some bits to skip
    case kCGImageAlphaOnly:
        return bits_per_component;
    }
    return 0;
}

static bool is_finite_list(const CGFloat *values, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (!isfinite(values[i]))
            return false;
    return true;
}

// `space` is NULL for a mask, which has one component.
static CGImageRef image_create(size_t width, size_t height, size_t bits_per_component,
                               size_t bits_per_pixel, size_t bytes_per_row, CGColorSpaceRef space,
                               CGBitmapInfo info, CGDataProviderRef provider, const CGFloat *decode,
                               bool should_interpolate, CGColorRenderingIntent intent)
{
    size_t components = space != NULL ? CGColorSpaceGetNumberOfComponents(space) : 1;
    size_t needed = bits_needed(components, bits_per_component, info);
    CGImageRef image;

    if (width == 0 || height == 0 || width > IMAGE_MAX_SIZE || height > IMAGE_MAX_SIZE ||
        provider == NULL || needed == 0 || bits_per_pixel < needed || bits_per_pixel > 256 ||
        bytes_per_row < (width * bits_per_pixel + 7) / 8 || bytes_per_row > SIZE_MAX / height) {
        REPORT_MISUSE("the sizes do not describe an image");
        return NULL;
    }
    if (decode != NULL && !is_finite_list(decode, 2 * components))
        return NULL;
    image = object_create(CGImageGetTypeID(), sizeof(*image));
    if (image == NULL)
        return NULL;
    image->width = width;
    image->height = height;
    image->bits_per_component = bits_per_component;
    image->bits_per_pixel = bits_per_pixel;
    image->bytes_per_row = bytes_per_row;
    image->is_mask = space == NULL;
    image->should_interpolate = should_interpolate;
    image->bitmap_info = info;
    image->intent = intent;
    image->space = CGColorSpaceRetain(space);
    image->provider = CGDataProviderRetain(provider);
    image->component_count = components;
    image->has_decode = decode != NULL;
    if (decode != NULL)
        memcpy(image->decode, decode, 2 * components * sizeof(CGFloat));
    return image;
}

CGImageRef CGImageCreate(size_t width, size_t height, size_t bitsPerComponent, size_t bitsPerPixel,
                         size_t bytesPerRow, CGColorSpaceRef space, CGBitmapInfo bitmapInfo,
                         CGDataProviderRef provider, const CGFloat *decode, bool shouldInterpolate,
                         CGColorRenderingIntent intent)
{
    if (space == NULL) {
        REPORT_MISUSE("the color space is NULL");
        return NULL;
    }
    return image_create(width, height, bitsPerComponent, bitsPerPixel, bytesPerRow, space,
                        bitmapInfo, provider, decode, shouldInterpolate, intent);
}

CGImageRef CGImageMaskCreate(size_t width, size_t height, size_t bitsPerComponent,
                             size_t bitsPerPixel, size_t bytesPerRow, CGDataProviderRef provider,
                             const CGFloat *decode, bool shouldInterpolate)
{
    return image_create(width, height, bitsPerComponent, bitsPerPixel, bytesPerRow, NULL,
                        (CGBitmapInfo)kCGImageAlphaNone, provider, decode, shouldInterpolate,
                        kCGRenderingIntentDefault);
}

// A new image that shares what `image` has.
static CGImageRef image_duplicate(CGImageRef image)
{
    CGImageRef copy = image_create(
        image->width, image->height, image->bits_per_component, image->bits_per_pixel,
        image->bytes_per_row, image->space, image->bitmap_info, image->provider,
        image->has_decode ? image->decode : NULL, image->should_interpolate, image->intent);

    if (copy != NULL) {
        copy->has_masking_colors = image->has_masking_colors;
        memcpy(copy->masking_colors, image->masking_colors, sizeof(copy->masking_colors));
        copy->mask = CGImageRetain(image->mask);
        copy->mask_area = image->mask_area;
    }
    return copy;
}

// An image cannot change, so a copy is the image itself.
CGImageRef CGImageCreateCopy(CGImageRef image)
{
    return CGImageRetain(image);
}

CGImageRef CGImageCreateCopyWithColorSpace(CGImageRef image, CGColorSpaceRef space)
{
    CGImageRef copy;

    if (image == NULL || space == NULL || image->is_mask ||
        CGColorSpaceGetNumberOfComponents(space) != image->component_count)
        return NULL;
    copy = image_duplicate(image);
    if (copy != NULL) {
        CGColorSpaceRelease(copy->space);
        copy->space = CGColorSpaceRetain(space);
    }
    return copy;
}

// The columns from bit `first` on of each row, moved to the start of a row of `row` bytes. Needed
// where a pixel does not begin at a byte.
static CGDataProviderRef repack(CGImageRef image, size_t first, size_t y, size_t width,
                                size_t height, size_t row)
{
    struct provider_bytes from;
    CGDataProviderRef provider = NULL;
    CFMutableDataRef data = CFDataCreateMutable(NULL, 0);
    size_t bits = width * image->bits_per_pixel, shift = first % 8;

    if (data == NULL)
        return NULL;
    CFDataSetLength(data, (CFIndex)(row * height));
    if (CFDataGetLength(data) == (CFIndex)(row * height) &&
        provider_bytes_get(image->provider, &from)) {
        uint8_t *to = CFDataGetMutableBytePtr(data);

        for (size_t i = 0; i < height; i++) {
            size_t start = (y + i) * image->bytes_per_row + first / 8;

            for (size_t k = 0; k * 8 < bits; k++) {
                unsigned high = start + k < from.size ? from.bytes[start + k] : 0;
                unsigned low = start + k + 1 < from.size ? from.bytes[start + k + 1] : 0;

                to[i * row + k] = (uint8_t)((high << 8 | low) >> (8 - shift));
            }
        }
        provider_bytes_release(image->provider, &from);
        provider = CGDataProviderCreateWithCFData(data);
    }
    CFRelease(data);
    return provider;
}

// The new image's description fits its own provider: the first byte is the first pixel's.
CGImageRef CGImageCreateWithImageInRect(CGImageRef image, CGRect rect)
{
    CGImageRef part = NULL;
    CGDataProviderRef provider;
    size_t x, y, width, height, first, row;

    if (image == NULL)
        return NULL;
    rect = CGRectIntersection(CGRectIntegral(rect),
                              CGRectMake(0, 0, (CGFloat)image->width, (CGFloat)image->height));
    if (!(rect.size.width >= 1 && rect.size.height >= 1)) // null, or not a number
        return NULL;
    x = (size_t)rect.origin.x;
    y = (size_t)rect.origin.y;
    width = (size_t)rect.size.width;
    height = (size_t)rect.size.height;
    if (x == 0 && y == 0 && width == image->width && height == image->height)
        return CGImageRetain(image);
    first = x * image->bits_per_pixel;
    row = image->bytes_per_row;
    if (first % 8 == 0) {
        size_t last_row = (width * image->bits_per_pixel + 7) / 8;

        provider = provider_create_part(image->provider, y * row + first / 8,
                                        (height - 1) * row + last_row);
    }
    else {
        row = (width * image->bits_per_pixel + 7) / 8;
        provider = repack(image, first, y, width, height, row);
    }
    if (provider != NULL)
        part = image_create(width, height, image->bits_per_component, image->bits_per_pixel, row,
                            image->space, image->bitmap_info, provider,
                            image->has_decode ? image->decode : NULL, image->should_interpolate,
                            image->intent);
    CGDataProviderRelease(provider);
    if (part != NULL && image->has_masking_colors) {
        part->has_masking_colors = true;
        memcpy(part->masking_colors, image->masking_colors, sizeof(part->masking_colors));
    }
    if (part != NULL && image->mask != NULL) {
        // The mask stays whole; what it covers is a part of it now.
        CGSize unit = CGSizeMake(image->mask_area.size.width / (CGFloat)image->width,
                                 image->mask_area.size.height / (CGFloat)image->height);

        part->mask = CGImageRetain(image->mask);
        part->mask_area = CGRectMake(image->mask_area.origin.x + rect.origin.x * unit.width,
                                     image->mask_area.origin.y + rect.origin.y * unit.height,
                                     rect.size.width * unit.width, rect.size.height * unit.height);
    }
    return part;
}

// The mask is an image mask, or a grey image without alpha whose samples are the coverage.
CGImageRef CGImageCreateWithMask(CGImageRef image, CGImageRef mask)
{
    CGImageRef masked;

    if (image == NULL || mask == NULL || image->is_mask || image->mask != NULL ||
        image->has_masking_colors || mask->mask != NULL || mask->has_masking_colors)
        return NULL;
    if (!mask->is_mask && (CGColorSpaceGetModel(mask->space) != kCGColorSpaceModelMonochrome ||
                           CGImageGetAlphaInfo(mask) != kCGImageAlphaNone))
        return NULL;
    masked = image_duplicate(image);
    if (masked != NULL) {
        masked->mask = CGImageRetain(mask);
        masked->mask_area = CGRectMake(0, 0, 1, 1);
    }
    return masked;
}

// `components` has the least and the greatest value of each component that is not painted.
CGImageRef CGImageCreateWithMaskingColors(CGImageRef image, const CGFloat *components)
{
    CGImageRef masked;

    if (image == NULL || components == NULL || image->is_mask || image->mask != NULL ||
        image->has_masking_colors || CGImageGetAlphaInfo(image) != kCGImageAlphaNone ||
        !is_finite_list(components, 2 * image->component_count))
        return NULL;
    masked = image_duplicate(image);
    if (masked != NULL) {
        masked->has_masking_colors = true;
        memcpy(masked->masking_colors, components, 2 * image->component_count * sizeof(CGFloat));
    }
    return masked;
}

// ---- asking ----

bool CGImageIsMask(CGImageRef image)
{
    return image != NULL && image->is_mask;
}

size_t CGImageGetWidth(CGImageRef image)
{
    return image != NULL ? image->width : 0;
}

size_t CGImageGetHeight(CGImageRef image)
{
    return image != NULL ? image->height : 0;
}

size_t CGImageGetBitsPerComponent(CGImageRef image)
{
    return image != NULL ? image->bits_per_component : 0;
}

size_t CGImageGetBitsPerPixel(CGImageRef image)
{
    return image != NULL ? image->bits_per_pixel : 0;
}

size_t CGImageGetBytesPerRow(CGImageRef image)
{
    return image != NULL ? image->bytes_per_row : 0;
}

CGColorSpaceRef CGImageGetColorSpace(CGImageRef image)
{
    return image != NULL ? image->space : NULL;
}

CGImageAlphaInfo CGImageGetAlphaInfo(CGImageRef image)
{
    return (CGImageAlphaInfo)(CGImageGetBitmapInfo(image) & kCGBitmapAlphaInfoMask);
}

CGDataProviderRef CGImageGetDataProvider(CGImageRef image)
{
    return image != NULL ? image->provider : NULL;
}

const CGFloat *CGImageGetDecode(CGImageRef image)
{
    return image != NULL && image->has_decode ? image->decode : NULL;
}

bool CGImageGetShouldInterpolate(CGImageRef image)
{
    return image != NULL && image->should_interpolate;
}

CGColorRenderingIntent CGImageGetRenderingIntent(CGImageRef image)
{
    return image != NULL ? image->intent : kCGRenderingIntentDefault;
}

CGBitmapInfo CGImageGetBitmapInfo(CGImageRef image)
{
    return image != NULL ? image->bitmap_info : 0;
}

CGImageByteOrderInfo CGImageGetByteOrderInfo(CGImageRef image)
{
    return (CGImageByteOrderInfo)(CGImageGetBitmapInfo(image) & kCGBitmapByteOrderMask);
}

// What the other fields of the bitmap info leave; its own mask is not documented.
CGImagePixelFormatInfo CGImageGetPixelFormatInfo(CGImageRef image)
{
    return (CGImagePixelFormatInfo)(CGImageGetBitmapInfo(image) &
                                    ~(CGBitmapInfo)(kCGBitmapAlphaInfoMask |
                                                    kCGBitmapFloatInfoMask |
                                                    kCGBitmapByteOrderMask));
}

// The type of the file an image came from; images from memory have none.
CFStringRef CGImageGetUTType(CGImageRef image)
{
    (void)image;
    return NULL;
}
