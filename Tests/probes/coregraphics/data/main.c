// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks which callbacks of a CGDataProvider and of a CGDataConsumer are called, in which
// order and with which arguments, when the data is copied, when an image that reads the
// provider is drawn, when a PDF context writes to a consumer, and when the release
// callbacks run.

#include "../cg.h"

#include <sys/stat.h>

#define COUNT_OF(list) (sizeof(list) / sizeof((list)[0]))

// The calls seen since the last report. A call that repeats the one before it is
// counted, not listed again.
static struct {
    char text[64];
    unsigned times;
} calls[48];
static size_t call_count;
static unsigned calls_dropped;

__attribute__((format(printf, 1, 2))) static void record(const char *format, ...)
{
    char text[64];
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    if (call_count > 0 && strcmp(calls[call_count - 1].text, text) == 0) {
        calls[call_count - 1].times++;
        return;
    }
    if (call_count == COUNT_OF(calls)) {
        calls_dropped++;
        return;
    }
    memcpy(calls[call_count].text, text, sizeof(text));
    calls[call_count].times = 1;
    call_count++;
}

static void forget(void)
{
    call_count = 0;
    calls_dropped = 0;
}

// Prints the calls made during one step and forgets them.
static void report(const char *check, const char *name, const char *step)
{
    if (call_count == 0)
        probe_note(check, "case=%s step=%s calls=none", name, step);
    for (size_t i = 0; i < call_count; i++)
        probe_note(check, "case=%s step=%s call=%zu text=%s times=%u", name, step, i, calls[i].text,
                   calls[i].times);
    if (calls_dropped != 0)
        probe_note(check, "case=%s step=%s more-calls-not-listed=%u", name, step, calls_dropped);
    forget();
}

// 50 by 50 pixels of four bytes: 10000 bytes.
static uint8_t pixels[10000];

struct source {
    size_t position;
};

static size_t source_get_bytes(void *info, void *buffer, size_t count)
{
    struct source *source = info;
    size_t left = sizeof(pixels) - source->position;
    size_t given = count < left ? count : left;

    memcpy(buffer, pixels + source->position, given);
    source->position += given;
    record("getBytes(%zu)=%zu", count, given);
    return given;
}

static off_t source_skip(void *info, off_t count)
{
    struct source *source = info;
    size_t left = sizeof(pixels) - source->position;
    size_t skipped = count < 0 ? 0 : (size_t)count < left ? (size_t)count : left;

    source->position += skipped;
    record("skip(%lld)=%zu", (long long)count, skipped);
    return (off_t)skipped;
}

static void source_rewind(void *info)
{
    struct source *source = info;

    source->position = 0;
    record("rewind");
}

static void source_release(void *info)
{
    (void)info;
    record("releaseInfo");
}

static const void *source_pointer(void *info)
{
    (void)info;
    record("getBytePointer");
    return pixels;
}

static void source_release_pointer(void *info, const void *pointer)
{
    (void)info;
    record("releaseBytePointer(%s)", pointer == (const void *)pixels ? "same" : "different");
}

static size_t source_at(void *info, void *buffer, off_t position, size_t count)
{
    size_t given = 0;

    (void)info;
    if (position >= 0 && (size_t)position < sizeof(pixels)) {
        size_t left = sizeof(pixels) - (size_t)position;
        given = count < left ? count : left;
        memcpy(buffer, pixels + position, given);
    }
    record("getBytesAtPosition(%lld,%zu)=%zu", (long long)position, count, given);
    return given;
}

static void source_release_data(void *info, const void *data, size_t size)
{
    (void)info;
    record("releaseData(%s,%zu)", data == (const void *)pixels ? "same" : "different", size);
}

static struct source sequential_source, direct_source, data_source;

static const CGDataProviderSequentialCallbacks sequential_callbacks = {
    0, source_get_bytes, source_skip, source_rewind, source_release,
};
static const CGDataProviderDirectCallbacks direct_callbacks = {
    0, source_pointer, source_release_pointer, source_at, source_release,
};
static const CGDataProviderDirectCallbacks position_callbacks = {
    0, NULL, NULL, source_at, source_release,
};

enum kind { kind_sequential, kind_direct, kind_position, kind_data };

static CGDataProviderRef provider_of(enum kind kind)
{
    switch (kind) {
    case kind_sequential:
        sequential_source.position = 0;
        return CGDataProviderCreateSequential(&sequential_source, &sequential_callbacks);
    case kind_direct:
        return CGDataProviderCreateDirect(&direct_source, (off_t)sizeof(pixels), &direct_callbacks);
    case kind_position:
        return CGDataProviderCreateDirect(&direct_source, (off_t)sizeof(pixels),
                                          &position_callbacks);
    default:
        return CGDataProviderCreateWithData(&data_source, pixels, sizeof(pixels),
                                            source_release_data);
    }
}

static void copy_once(const char *check, const char *name, const char *step,
                      CGDataProviderRef provider)
{
    CFDataRef data = CGDataProviderCopyData(provider);

    if (data == NULL)
        probe_note(check, "case=%s step=%s data=null", name, step);
    else
        probe_note(check, "case=%s step=%s length=%ld pointer=%s equal-bytes=%d", name, step,
                   (long)CFDataGetLength(data),
                   CFDataGetBytePtr(data) == pixels ? "same" : "different",
                   CFDataGetLength(data) == (CFIndex)sizeof(pixels) &&
                       memcmp(CFDataGetBytePtr(data), pixels, sizeof(pixels)) == 0);
    report(check, name, step);
    if (data != NULL) {
        CFRelease(data);
        char after[64];
        snprintf(after, sizeof(after), "%s-data-released", step);
        report(check, name, after);
    }
}

// What copying the data twice calls, and what releasing the provider calls.
static void copy_flow(const char *check, const char *name, enum kind kind)
{
    CGDataProviderRef provider;

    forget();
    provider = provider_of(kind);
    probe_note(check, "case=%s step=created made=%d", name, provider != NULL);
    report(check, name, "created");
    if (provider == NULL)
        return;
    copy_once(check, name, "copy-data", provider);
    copy_once(check, name, "copy-data-again", provider);
    CGDataProviderRelease(provider);
    report(check, name, "provider-released");
}

// What an image that reads the provider calls: when it is made, when the provider is
// released, when it is drawn at its own size, twice, and when it is released.
static void image_flow(const char *check, const char *name, enum kind kind)
{
    char hex[16];
    CGDataProviderRef provider;
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    struct cg_canvas canvas = cg_canvas_rgba(50, 50);

    forget();
    provider = provider_of(kind);
    CGImageRef image =
        CGImageCreate(50, 50, 8, 32, 200, srgb, (CGBitmapInfo)kCGImageAlphaNoneSkipLast, provider,
                      NULL, false, kCGRenderingIntentDefault);
    probe_note(check, "case=%s step=image-created provider=%d image=%d", name, provider != NULL,
               image != NULL);
    report(check, name, "image-created");
    CGDataProviderRelease(provider);
    report(check, name, "provider-released");
    if (image != NULL) {
        CGContextDrawImage(canvas.context, CGRectMake(0, 0, 50, 50), image);
        probe_note(check, "case=%s step=drawn first-pixel=%s", name, cg_hex(hex, canvas.bytes, 4));
        report(check, name, "drawn");
        cg_canvas_clear(&canvas);
        CGContextDrawImage(canvas.context, CGRectMake(0, 0, 50, 50), image);
        probe_note(check, "case=%s step=drawn-again first-pixel=%s", name,
                   cg_hex(hex, canvas.bytes, 4));
        report(check, name, "drawn-again");
        CGImageRelease(image);
        report(check, name, "image-released");
    }
    cg_canvas_free(&canvas);
    CGColorSpaceRelease(srgb);
}

static void check_sequential(void)
{
    copy_flow("sequential", "copy", kind_sequential);
    image_flow("sequential", "image", kind_sequential);
}

static void position_only(void)
{
    copy_flow("direct", "position-only-copy", kind_position);
    image_flow("direct", "position-only-image", kind_position);
}

static void check_direct(void)
{
    copy_flow("direct", "pointer-copy", kind_direct);
    image_flow("direct", "pointer-image", kind_direct);
    cg_child("direct", "position-only", position_only);
}

static void check_with_data(void)
{
    copy_flow("with-data", "copy", kind_data);
    image_flow("with-data", "image", kind_data);
}

static void check_cfdata(void)
{
    static const uint8_t first[4] = {1, 2, 3, 4};
    static const uint8_t more[2] = {5, 6};
    char hex[16];
    CFDataRef fixed = CFDataCreate(kCFAllocatorDefault, pixels, 64);
    CFMutableDataRef growing = CFDataCreateMutable(kCFAllocatorDefault, 0);

    must(fixed != NULL && growing != NULL, "CFData");
    long before = (long)CFGetRetainCount(fixed);
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(fixed);
    long held = (long)CFGetRetainCount(fixed);
    CFDataRef copy = provider != NULL ? CGDataProviderCopyData(provider) : NULL;
    long copied = (long)CFGetRetainCount(fixed);
    probe_note("cfdata",
               "case=immutable made=%d retain-before=%ld retain-with-provider=%ld "
               "retain-after-copy=%ld copy=%s copy-length=%ld copy-bytes=%s",
               provider != NULL, before, held, copied,
               copy == NULL    ? "null"
               : copy == fixed ? "same"
                               : "different",
               copy != NULL ? (long)CFDataGetLength(copy) : -1L,
               copy == NULL                                        ? "null"
               : CFDataGetBytePtr(copy) == CFDataGetBytePtr(fixed) ? "same"
                                                                   : "different");
    if (copy != NULL)
        CFRelease(copy);
    CGDataProviderRelease(provider);
    probe_note("cfdata", "case=immutable-provider-released retain=%ld",
               (long)CFGetRetainCount(fixed));
    CFRelease(fixed);

    CFDataAppendBytes(growing, first, 4);
    before = (long)CFGetRetainCount(growing);
    provider = CGDataProviderCreateWithCFData(growing);
    held = (long)CFGetRetainCount(growing);
    copy = provider != NULL ? CGDataProviderCopyData(provider) : NULL;
    probe_note("cfdata",
               "case=mutable-unchanged made=%d retain-before=%ld retain-with-provider=%ld "
               "copy=%s copy-length=%ld copy-hex=%s",
               provider != NULL, before, held,
               copy == NULL                 ? "null"
               : copy == (CFDataRef)growing ? "same"
                                            : "different",
               copy != NULL ? (long)CFDataGetLength(copy) : -1L,
               copy != NULL && CFDataGetLength(copy) == 4 ? cg_hex(hex, CFDataGetBytePtr(copy), 4)
                                                          : "-");
    CFDataGetMutableBytePtr(growing)[0] = 0xee;
    if (copy != NULL) {
        probe_note("cfdata", "case=mutable-earlier-copy-after-byte-change copy-length=%ld hex=%s",
                   (long)CFDataGetLength(copy),
                   CFDataGetLength(copy) == 4 ? cg_hex(hex, CFDataGetBytePtr(copy), 4) : "-");
        CFRelease(copy);
    }
    copy = provider != NULL ? CGDataProviderCopyData(provider) : NULL;
    if (copy != NULL) {
        probe_note("cfdata", "case=mutable-byte-changed copy-length=%ld hex=%s",
                   (long)CFDataGetLength(copy),
                   CFDataGetLength(copy) == 4 ? cg_hex(hex, CFDataGetBytePtr(copy), 4) : "-");
        CFRelease(copy);
    }
    else {
        probe_note("cfdata", "case=mutable-byte-changed copy=null");
    }
    CFDataAppendBytes(growing, more, 2);
    copy = provider != NULL ? CGDataProviderCopyData(provider) : NULL;
    if (copy != NULL) {
        CFIndex length = CFDataGetLength(copy);
        probe_note("cfdata", "case=mutable-grown copy-length=%ld hex=%s", (long)length,
                   length > 0 && length <= 6 ? cg_hex(hex, CFDataGetBytePtr(copy), (size_t)length)
                                             : "-");
        CFRelease(copy);
    }
    else {
        probe_note("cfdata", "case=mutable-grown copy=null");
    }
    CGDataProviderRelease(provider);
    CFRelease(growing);
}

static CFURLRef url_of(const char *path)
{
    return CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault, (const UInt8 *)path,
                                                   (CFIndex)strlen(path), false);
}

static const char *file_path;
static const char *file_case;
static bool file_by_url;

static void file_case_body(void)
{
    CFURLRef url = file_by_url ? url_of(file_path) : NULL;
    CGDataProviderRef provider = file_by_url ? CGDataProviderCreateWithURL(url)
                                             : CGDataProviderCreateWithFilename(file_path);
    CFDataRef data = provider != NULL ? CGDataProviderCopyData(provider) : NULL;

    probe_note("file", "case=%s provider=%d data=%s length=%ld equal-bytes=%d", file_case,
               provider != NULL,
               provider == NULL ? "-"
               : data != NULL   ? "made"
                                : "null",
               data != NULL ? (long)CFDataGetLength(data) : -1L,
               data != NULL && CFDataGetLength(data) == 100 &&
                   memcmp(CFDataGetBytePtr(data), pixels, 100) == 0);
    if (data != NULL)
        CFRelease(data);
    CGDataProviderRelease(provider);
    if (url != NULL)
        CFRelease(url);
}

static void check_file(void)
{
    static const struct {
        const char *name;
        const char *path;
        bool by_url;
    } cases[] = {
        {"filename-present", "hundred.bin", false},  {"url-present", "hundred.bin", true},
        {"filename-missing", "missing.bin", false},  {"url-missing", "missing.bin", true},
        {"filename-empty-file", "empty.bin", false}, {"url-empty-file", "empty.bin", true},
    };
    FILE *file = fopen("hundred.bin", "wb");

    must(file != NULL, "fopen hundred.bin");
    must(fwrite(pixels, 1, 100, file) == 100, "fwrite");
    must(fclose(file) == 0, "fclose");
    file = fopen("empty.bin", "wb");
    must(file != NULL, "fopen empty.bin");
    must(fclose(file) == 0, "fclose");
    for (size_t i = 0; i < COUNT_OF(cases); i++) {
        file_case = cases[i].name;
        file_path = cases[i].path;
        file_by_url = cases[i].by_url;
        cg_child("file", file_case, file_case_body);
    }
}

static const char *info_text(CGDataProviderRef provider, const void *given, const void *object)
{
    const void *info = provider != NULL ? CGDataProviderGetInfo(provider) : NULL;

    if (provider == NULL)
        return "no-provider";
    if (info == NULL)
        return "null";
    if (info == given)
        return "the-info-given";
    if (info == object)
        return "the-object-given";
    return "other";
}

static void check_info(void)
{
    CGDataProviderRef provider;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, pixels, 64);
    CFURLRef url = url_of("hundred.bin");

    provider = provider_of(kind_sequential);
    probe_note("info", "case=sequential info=%s", info_text(provider, &sequential_source, NULL));
    CGDataProviderRelease(provider);
    provider = provider_of(kind_direct);
    probe_note("info", "case=direct info=%s", info_text(provider, &direct_source, NULL));
    CGDataProviderRelease(provider);
    provider = provider_of(kind_data);
    probe_note("info", "case=with-data info=%s", info_text(provider, &data_source, pixels));
    CGDataProviderRelease(provider);
    provider = CGDataProviderCreateWithCFData(data);
    probe_note("info", "case=cfdata info=%s", info_text(provider, NULL, data));
    CGDataProviderRelease(provider);
    provider = CGDataProviderCreateWithFilename("hundred.bin");
    probe_note("info", "case=filename info=%s", info_text(provider, NULL, NULL));
    CGDataProviderRelease(provider);
    provider = CGDataProviderCreateWithURL(url);
    probe_note("info", "case=url info=%s", info_text(provider, NULL, url));
    CGDataProviderRelease(provider);
    forget();
    CFRelease(url);
    CFRelease(data);
}

static struct {
    unsigned chunks;
    size_t total;
    uint8_t first[8];
    size_t first_count;
    int released;
} sink;

static size_t sink_put(void *info, const void *buffer, size_t count)
{
    const uint8_t *bytes = buffer;

    (void)info;
    for (size_t i = 0; i < count && sink.first_count < sizeof(sink.first); i++)
        sink.first[sink.first_count++] = bytes[i];
    sink.chunks++;
    sink.total += count;
    return count;
}

static void sink_release(void *info)
{
    (void)info;
    sink.released++;
}

// One page with one filled rectangle, then the document is closed.
static void pdf_page(CGContextRef context)
{
    CGPDFContextBeginPage(context, NULL);
    CGContextSetRGBFillColor(context, 1, 0, 0, 1);
    CGContextFillRect(context, CGRectMake(10, 10, 50, 50));
    CGPDFContextEndPage(context);
    CGPDFContextClose(context);
}

static void check_consumer(void)
{
    static const CGDataConsumerCallbacks callbacks = {sink_put, sink_release};
    static int token;
    char hex[32];
    struct stat status;
    CGRect box = CGRectMake(0, 0, 100, 100);

    memset(&sink, 0, sizeof(sink));
    CGDataConsumerRef consumer = CGDataConsumerCreate(&token, &callbacks);
    CGContextRef context = consumer != NULL ? CGPDFContextCreate(consumer, &box, NULL) : NULL;
    probe_note("consumer",
               "case=pdf step=1-context-created consumer=%d context=%d chunks=%u "
               "released=%d",
               consumer != NULL, context != NULL, sink.chunks, sink.released);
    CGDataConsumerRelease(consumer);
    probe_note("consumer", "case=pdf step=2-consumer-released chunks=%u released=%d", sink.chunks,
               sink.released);
    if (context != NULL) {
        pdf_page(context);
        probe_note("consumer", "case=pdf step=3-closed chunks-so-far=%d released=%d",
                   sink.chunks != 0, sink.released);
        CGContextRelease(context);
    }
    probe_note("consumer", "case=pdf step=4-context-released released=%d", sink.released);
    probe_note("consumer", "case=pdf chunks=%u total=%zu first-bytes=%s", sink.chunks, sink.total,
               cg_hex(hex, sink.first, sink.first_count));

    CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorDefault, 0);
    must(data != NULL, "CFData");
    consumer = CGDataConsumerCreateWithCFData(data);
    context = consumer != NULL ? CGPDFContextCreate(consumer, &box, NULL) : NULL;
    CGDataConsumerRelease(consumer);
    if (context != NULL) {
        pdf_page(context);
        CGContextRelease(context);
    }
    probe_note("consumer", "case=pdf-cfdata consumer=%d context=%d length=%ld", consumer != NULL,
               context != NULL, (long)CFDataGetLength(data));
    CFRelease(data);

    CFURLRef url = url_of("page.pdf");
    must(url != NULL, "CFURL");
    consumer = CGDataConsumerCreateWithURL(url);
    context = consumer != NULL ? CGPDFContextCreate(consumer, &box, NULL) : NULL;
    CGDataConsumerRelease(consumer);
    if (context != NULL) {
        pdf_page(context);
        CGContextRelease(context);
    }
    if (stat("page.pdf", &status) == 0)
        probe_note("consumer", "case=pdf-url consumer=%d context=%d file-length=%lld",
                   consumer != NULL, context != NULL, (long long)status.st_size);
    else
        probe_note("consumer", "case=pdf-url consumer=%d context=%d file=missing", consumer != NULL,
                   context != NULL);
    CFRelease(url);
}

static void check_typeid(void)
{
    char text[128];
    CFStringRef provider = CFCopyTypeIDDescription(CGDataProviderGetTypeID());
    CFStringRef consumer = CFCopyTypeIDDescription(CGDataConsumerGetTypeID());

    probe_note("typeid", "case=provider description=%s", cg_string(text, sizeof(text), provider));
    probe_note("typeid", "case=consumer description=%s", cg_string(text, sizeof(text), consumer));
    if (provider != NULL)
        CFRelease(provider);
    if (consumer != NULL)
        CFRelease(consumer);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    for (size_t i = 0; i < sizeof(pixels); i += 4) {
        pixels[i] = 0x40;
        pixels[i + 1] = 0x80;
        pixels[i + 2] = 0xc0;
        pixels[i + 3] = (uint8_t)(i / 4);
    }
    check_sequential();
    check_direct();
    check_with_data();
    check_cfdata();
    check_file();
    check_info();
    check_consumer();
    check_typeid();
    return 0;
}
