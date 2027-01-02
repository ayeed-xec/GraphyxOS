// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The stand-in under arbitrary bytes: UTF-8 in and out against a decoder written here, and a
// CFMutableData against a plain buffer. Built for libFuzzer, or with FUZZ_STANDALONE as a loop.
#include "cf_standin.h"

#include <CoreFoundation/CoreFoundation.h>

#define REQUIRE(condition)                                                                         \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "fuzz.c:%d: %s\n", __LINE__, #condition);                              \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

// The UTF-16 length of the text, or -1 if it is not UTF-8. Table 3-7 of the Unicode Standard.
static long utf16_length(const unsigned char *s, size_t n)
{
    static const struct {
        unsigned char first, last, low, high;
        int trail;
    } rows[] = {
        {0x00, 0x7f, 0, 0, 0},       {0xc2, 0xdf, 0x80, 0xbf, 1}, {0xe0, 0xe0, 0xa0, 0xbf, 2},
        {0xe1, 0xec, 0x80, 0xbf, 2}, {0xed, 0xed, 0x80, 0x9f, 2}, {0xee, 0xef, 0x80, 0xbf, 2},
        {0xf0, 0xf0, 0x90, 0xbf, 3}, {0xf1, 0xf3, 0x80, 0xbf, 3}, {0xf4, 0xf4, 0x80, 0x8f, 3}};
    long units = 0;

    for (size_t i = 0; i < n;) {
        size_t row = 0;

        while (row < 9 && (s[i] < rows[row].first || s[i] > rows[row].last))
            row++;
        if (row == 9 || n - i <= (size_t)rows[row].trail)
            return -1;
        for (int t = 1; t <= rows[row].trail; t++) {
            unsigned char low = t == 1 ? rows[row].low : 0x80,
                          high = t == 1 ? rows[row].high : 0xbf;

            if (s[i + (size_t)t] < low || s[i + (size_t)t] > high)
                return -1;
        }
        units += rows[row].trail == 3 ? 2 : 1;
        i += (size_t)rows[row].trail + 1;
    }
    return units;
}

static void try_string(const unsigned char *bytes, size_t size)
{
    char *text = malloc(size + 1), *back = malloc(size + 1);

    REQUIRE(text != NULL && back != NULL);
    memcpy(text, bytes, size);
    text[size] = '\0';
    size = strlen(text);

    long units = utf16_length((const unsigned char *)text, size);
    CFStringRef string = CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);

    REQUIRE((string != NULL) == (units >= 0));
    if (string != NULL) {
        REQUIRE(CFStringGetLength(string) == units);
        REQUIRE(CFStringGetCString(string, back, (CFIndex)size + 1, kCFStringEncodingUTF8));
        REQUIRE(strcmp(text, back) == 0);
        REQUIRE(!CFStringGetCString(string, back, (CFIndex)size, kCFStringEncodingUTF8));

        CFStringRef formatted = CFStringCreateWithFormat(NULL, NULL, CFSTR("%s"), text);

        REQUIRE(CFEqual(formatted, string) && CFHash(formatted) == CFHash(string));
        CFRelease(formatted);
        CFRelease(string);
    }
    free(text);
    free(back);
}

static void try_data(const unsigned char *bytes, size_t size)
{
    unsigned char model[4096];
    size_t length = 0;
    CFMutableDataRef data = CFDataCreateMutable(NULL, 0);

    for (size_t i = 0; i + 2 < size; i += 3) {
        size_t a = bytes[i + 1], b = bytes[i + 2];

        if (bytes[i] % 3 == 0 && length + a <= sizeof model && a <= size) {
            CFDataAppendBytes(data, bytes, (CFIndex)a);
            memcpy(model + length, bytes, a);
            length += a;
        }
        else if (bytes[i] % 3 == 1) {
            size_t to = a * 16 + b % 16;

            CFDataSetLength(data, (CFIndex)to);
            if (to > length)
                memset(model + length, 0, to - length);
            length = to;
        }
        else if (a <= length && b <= length - a) {
            CFDataDeleteBytes(data, CFRangeMake((CFIndex)a, (CFIndex)b));
            memmove(model + a, model + a + b, length - a - b);
            length -= b;
        }
        REQUIRE(CFDataGetLength(data) == (CFIndex)length);
        REQUIRE(memcmp(CFDataGetBytePtr(data), model, length) == 0);
    }
    CFRelease(data);
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    try_string(bytes, size);
    try_data(bytes, size);
    REQUIRE(cf_live_objects_total() == 0);
    return 0;
}

#ifdef FUZZ_STANDALONE
int main(void)
{
    // Bytes that are often part of valid UTF-8, so that both answers occur.
    static const unsigned char likely[] = {'a',  0xc3, 0xa9, 0xe2, 0x82, 0xac, 0xf0, 0x9f,
                                           0x98, 0x80, 0xed, 0xa0, 0xf4, 0x8f, 0xbf, 0xe0};
    uint32_t state = 1;
    unsigned char bytes[64];

    for (int round = 0; round < 200000; round++) {
        size_t size = (size_t)round % sizeof bytes;

        for (size_t i = 0; i < size; i++) {
            state = state * 1664525 + 1013904223;
            bytes[i] = round % 2 == 0 ? likely[state >> 28] : (unsigned char)(state >> 24);
        }
        LLVMFuzzerTestOneInput(bytes, size);
    }
    return 0;
}
#endif
