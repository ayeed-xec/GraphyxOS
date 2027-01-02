// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Colour spaces. There is one object for each named and device space, made on first use and never
// released for the last time. Pattern spaces are made for each call. Claims 42 to 49 of
// Docs/spec/CoreGraphics.md.

#include "objects.h"

const CFStringRef kCGColorSpaceSRGB = CFSTR("kCGColorSpaceSRGB");
const CFStringRef kCGColorSpaceLinearSRGB = CFSTR("kCGColorSpaceLinearSRGB");
const CFStringRef kCGColorSpaceExtendedSRGB = CFSTR("kCGColorSpaceExtendedSRGB");
const CFStringRef kCGColorSpaceExtendedLinearSRGB = CFSTR("kCGColorSpaceExtendedLinearSRGB");
const CFStringRef kCGColorSpaceDisplayP3 = CFSTR("kCGColorSpaceDisplayP3");
const CFStringRef kCGColorSpaceLinearDisplayP3 = CFSTR("kCGColorSpaceLinearDisplayP3");
const CFStringRef kCGColorSpaceExtendedDisplayP3 = CFSTR("kCGColorSpaceExtendedDisplayP3");
const CFStringRef kCGColorSpaceExtendedLinearDisplayP3 =
    CFSTR("kCGColorSpaceExtendedLinearDisplayP3");
const CFStringRef kCGColorSpaceGenericGrayGamma2_2 = CFSTR("kCGColorSpaceGenericGrayGamma2_2");
const CFStringRef kCGColorSpaceLinearGray = CFSTR("kCGColorSpaceLinearGray");
const CFStringRef kCGColorSpaceExtendedGray = CFSTR("kCGColorSpaceExtendedGray");
const CFStringRef kCGColorSpaceExtendedLinearGray = CFSTR("kCGColorSpaceExtendedLinearGray");

// For each space its name, and which spaces are its linear, extended and standard-range forms.
// A device space has the forms of the space it is treated as.
static const struct form {
    const CFStringRef *name;
    enum color_name linear, extended, standard;
} forms[COLOR_NAME_COUNT] = {
    [COLOR_SRGB] = {&kCGColorSpaceSRGB, COLOR_LINEAR_SRGB, COLOR_EXTENDED_SRGB, COLOR_SRGB},
    [COLOR_LINEAR_SRGB] = {&kCGColorSpaceLinearSRGB, COLOR_LINEAR_SRGB, COLOR_EXTENDED_LINEAR_SRGB,
                           COLOR_LINEAR_SRGB},
    [COLOR_EXTENDED_SRGB] = {&kCGColorSpaceExtendedSRGB, COLOR_EXTENDED_LINEAR_SRGB,
                             COLOR_EXTENDED_SRGB, COLOR_SRGB},
    [COLOR_EXTENDED_LINEAR_SRGB] = {&kCGColorSpaceExtendedLinearSRGB, COLOR_EXTENDED_LINEAR_SRGB,
                                    COLOR_EXTENDED_LINEAR_SRGB, COLOR_LINEAR_SRGB},
    [COLOR_DISPLAY_P3] = {&kCGColorSpaceDisplayP3, COLOR_LINEAR_DISPLAY_P3,
                          COLOR_EXTENDED_DISPLAY_P3, COLOR_DISPLAY_P3},
    [COLOR_LINEAR_DISPLAY_P3] = {&kCGColorSpaceLinearDisplayP3, COLOR_LINEAR_DISPLAY_P3,
                                 COLOR_EXTENDED_LINEAR_DISPLAY_P3, COLOR_LINEAR_DISPLAY_P3},
    [COLOR_EXTENDED_DISPLAY_P3] = {&kCGColorSpaceExtendedDisplayP3,
                                   COLOR_EXTENDED_LINEAR_DISPLAY_P3, COLOR_EXTENDED_DISPLAY_P3,
                                   COLOR_DISPLAY_P3},
    [COLOR_EXTENDED_LINEAR_DISPLAY_P3] = {&kCGColorSpaceExtendedLinearDisplayP3,
                                          COLOR_EXTENDED_LINEAR_DISPLAY_P3,
                                          COLOR_EXTENDED_LINEAR_DISPLAY_P3,
                                          COLOR_LINEAR_DISPLAY_P3},
    [COLOR_GRAY_GAMMA_2_2] = {&kCGColorSpaceGenericGrayGamma2_2, COLOR_LINEAR_GRAY,
                              COLOR_EXTENDED_GRAY, COLOR_GRAY_GAMMA_2_2},
    [COLOR_LINEAR_GRAY] = {&kCGColorSpaceLinearGray, COLOR_LINEAR_GRAY, COLOR_EXTENDED_LINEAR_GRAY,
                           COLOR_LINEAR_GRAY},
    [COLOR_EXTENDED_GRAY] = {&kCGColorSpaceExtendedGray, COLOR_EXTENDED_LINEAR_GRAY,
                             COLOR_EXTENDED_GRAY, COLOR_GRAY_GAMMA_2_2},
    [COLOR_EXTENDED_LINEAR_GRAY] = {&kCGColorSpaceExtendedLinearGray, COLOR_EXTENDED_LINEAR_GRAY,
                                    COLOR_EXTENDED_LINEAR_GRAY, COLOR_LINEAR_GRAY},
    [COLOR_DEVICE_RGB] = {NULL, COLOR_LINEAR_SRGB, COLOR_EXTENDED_SRGB, COLOR_DEVICE_RGB},
    [COLOR_DEVICE_GRAY] = {NULL, COLOR_LINEAR_GRAY, COLOR_EXTENDED_GRAY, COLOR_DEVICE_GRAY},
    // No linear and no extended form.
    [COLOR_DEVICE_CMYK] = {NULL, COLOR_NAME_COUNT, COLOR_NAME_COUNT, COLOR_DEVICE_CMYK},
};

static void space_finalize(CFTypeRef cf)
{
    CGColorSpaceRelease(((const struct CGColorSpace *)cf)->under);
}

// Two spaces are equal when they are the same object, because each exists once; pattern spaces
// when what is under them is equal, which is a choice: not measured.
static Boolean space_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    const struct CGColorSpace *a = cf1, *b = cf2;

    return a == b || (a->is_pattern && b->is_pattern && a->under == b->under);
}

bool color_space_equal(CGColorSpaceRef a, CGColorSpaceRef b)
{
    return a != NULL && b != NULL && space_equal(a, b);
}

static CFHashCode space_hash(CFTypeRef cf)
{
    const struct CGColorSpace *space = cf;

    if (!space->is_pattern)
        return space->which;
    return COLOR_NAME_COUNT + 1 + (space->under != NULL ? space->under->which : COLOR_NAME_COUNT);
}

// A device space has no constant, but it answers with a name.
static CFStringRef space_name(const struct CGColorSpace *space)
{
    // Measured without a base space only (coregraphics/color:space, Pattern).
    if (space->is_pattern)
        return space->under == NULL ? CFSTR("kCGColorSpaceColoredPattern") : NULL;
    switch (space->which) {
    case COLOR_DEVICE_RGB:
        return CFSTR("kCGColorSpaceDeviceRGB");
    case COLOR_DEVICE_GRAY:
        return CFSTR("kCGColorSpaceDeviceGray");
    case COLOR_DEVICE_CMYK:
        return CFSTR("kCGColorSpaceDeviceCMYK");
    default:
        return *forms[space->which].name;
    }
}

// The form is measured for sRGB (coregraphics/types:description). macOS ends it with the title of
// the space's profile; the other spaces give their name there.
static CFStringRef space_describe(CFTypeRef cf)
{
    const struct CGColorSpace *space = cf;
    CFStringRef title = space->which == COLOR_SRGB ? CFSTR("sRGB IEC61966-2.1") : space_name(space);

    // The words are ours: not measured.
    if (space->is_pattern)
        return CFStringCreateWithFormat(NULL, NULL, CFSTR("<CGColorSpace %p> (%s)"), cf,
                                        "kCGColorSpaceModelPattern");
    if (space->space->device)
        return CFStringCreateWithFormat(NULL, NULL, CFSTR("<CGColorSpace %p> (%@)"), cf, title);
    return CFStringCreateWithFormat(
        NULL, NULL, CFSTR("<CGColorSpace %p> (kCGColorSpaceICCBased; %s; %@)"), cf,
        space->space->model == COLOR_GRAY ? "kCGColorSpaceModelMonochrome"
                                          : "kCGColorSpaceModelRGB",
        title);
}

static const CFRuntimeClass space_class = {
    .className = "CGColorSpace",
    .finalize = space_finalize,
    .equal = space_equal,
    .hash = space_hash,
    .copyDebugDesc = space_describe,
};

static CFTypeID space_type;
static pthread_once_t space_once = PTHREAD_ONCE_INIT;

static void space_register(void)
{
    space_type = _CFRuntimeRegisterClass(&space_class);
}

CFTypeID CGColorSpaceGetTypeID(void)
{
    pthread_once(&space_once, space_register);
    return space_type;
}

CGColorSpaceRef CGColorSpaceRetain(CGColorSpaceRef space)
{
    if (space != NULL)
        CFRetain(space);
    return space;
}

void CGColorSpaceRelease(CGColorSpaceRef space)
{
    if (space != NULL)
        CFRelease(space);
}

CGColorSpaceRef color_space_shared(enum color_name which)
{
    static _Atomic(CGColorSpaceRef) shared[COLOR_NAME_COUNT];
    CGColorSpaceRef space, other = NULL;

    if ((unsigned)which >= COLOR_NAME_COUNT)
        return NULL;
    space = atomic_load_explicit(&shared[which], memory_order_acquire);
    if (space != NULL)
        return space;
    space = object_create(CGColorSpaceGetTypeID(), sizeof(*space));
    if (space == NULL)
        return NULL;
    space->which = which;
    space->space = color_named(which);
    if (atomic_compare_exchange_strong_explicit(&shared[which], &other, space, memory_order_acq_rel,
                                                memory_order_acquire))
        return space;
    CFRelease(space); // another thread was first
    return other;
}

static CGColorSpaceRef space_create(enum color_name which)
{
    return CGColorSpaceRetain(color_space_shared(which));
}

CGColorSpaceRef CGColorSpaceCreateDeviceGray(void)
{
    return space_create(COLOR_DEVICE_GRAY);
}

CGColorSpaceRef CGColorSpaceCreateDeviceRGB(void)
{
    return space_create(COLOR_DEVICE_RGB);
}

CGColorSpaceRef CGColorSpaceCreateDeviceCMYK(void)
{
    return space_create(COLOR_DEVICE_CMYK);
}

CGColorSpaceRef CGColorSpaceCreateWithName(CFStringRef name)
{
    if (name == NULL)
        return NULL;
    for (int i = 0; i < COLOR_NAME_COUNT; i++)
        if (forms[i].name != NULL && CFEqual(name, *forms[i].name))
            return space_create((enum color_name)i);
    return NULL;
}

// `baseSpace` is never a pattern space itself (S1 8.7.3.3).
CGColorSpaceRef CGColorSpaceCreatePattern(CGColorSpaceRef baseSpace)
{
    CGColorSpaceRef space;

    if (baseSpace != NULL && baseSpace->is_pattern)
        return NULL;
    space = object_create(CGColorSpaceGetTypeID(), sizeof(*space));
    if (space == NULL)
        return NULL;
    space->which = COLOR_NAME_COUNT;
    space->is_pattern = true;
    space->under = CGColorSpaceRetain(baseSpace);
    space->space = baseSpace != NULL ? baseSpace->space : NULL;
    return space;
}

CFStringRef CGColorSpaceGetName(CGColorSpaceRef space)
{
    return space != NULL ? space_name(space) : NULL;
}

CFStringRef CGColorSpaceCopyName(CGColorSpaceRef space)
{
    CFStringRef name = CGColorSpaceGetName(space);

    return name != NULL ? CFRetain(name) : NULL;
}

CGColorSpaceModel CGColorSpaceGetModel(CGColorSpaceRef space)
{
    if (space == NULL)
        return kCGColorSpaceModelUnknown;
    if (space->is_pattern)
        return kCGColorSpaceModelPattern;
    switch (space->space->model) {
    case COLOR_GRAY:
        return kCGColorSpaceModelMonochrome;
    case COLOR_RGB:
        return kCGColorSpaceModelRGB;
    case COLOR_CMYK:
        return kCGColorSpaceModelCMYK;
    }
    return kCGColorSpaceModelUnknown;
}

// Of a pattern space, those of the colour under a stencil.
size_t CGColorSpaceGetNumberOfComponents(CGColorSpaceRef space)
{
    return space != NULL && space->space != NULL ? color_component_count(space->space) : 0;
}

// Only pattern and indexed spaces have one, and the latter come in phase 6.
CGColorSpaceRef CGColorSpaceGetBaseColorSpace(CGColorSpaceRef space)
{
    return space != NULL ? space->under : NULL;
}

// The extended forms of sRGB, which hold every colour of P3, are wide as well
// (coregraphics/color:space-flags).
bool CGColorSpaceIsWideGamutRGB(CGColorSpaceRef space)
{
    if (space == NULL)
        return false;
    switch (space->which) {
    case COLOR_EXTENDED_SRGB:
    case COLOR_EXTENDED_LINEAR_SRGB:
    case COLOR_DISPLAY_P3:
    case COLOR_LINEAR_DISPLAY_P3:
    case COLOR_EXTENDED_DISPLAY_P3:
    case COLOR_EXTENDED_LINEAR_DISPLAY_P3:
        return true;
    default:
        return false;
    }
}

bool CGColorSpaceUsesExtendedRange(CGColorSpaceRef space)
{
    return space != NULL && space->space != NULL && space->space->extended;
}

// Every other space converts in both directions.
bool CGColorSpaceSupportsOutput(CGColorSpaceRef space)
{
    return !color_space_is_pattern(space);
}

// A pattern space has no other forms: a choice, not measured.

CGColorSpaceRef CGColorSpaceCreateExtended(CGColorSpaceRef space)
{
    return !color_space_is_pattern(space) ? space_create(forms[space->which].extended) : NULL;
}

CGColorSpaceRef CGColorSpaceCreateLinearized(CGColorSpaceRef space)
{
    return !color_space_is_pattern(space) ? space_create(forms[space->which].linear) : NULL;
}

CGColorSpaceRef CGColorSpaceCreateExtendedLinearized(CGColorSpaceRef space)
{
    enum color_name linear;

    if (color_space_is_pattern(space))
        return NULL;
    linear = forms[space->which].linear;
    return linear < COLOR_NAME_COUNT ? space_create(forms[linear].extended) : NULL;
}

CGColorSpaceRef CGColorSpaceCreateCopyWithStandardRange(CGColorSpaceRef space)
{
    return !color_space_is_pattern(space) ? space_create(forms[space->which].standard) : NULL;
}
