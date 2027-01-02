// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R251: the four normal forms of NSString where the documentation leaves room: whether a
// string that is normal already comes back as the same object, what happens to a surrogate
// that stands alone, and which lines of Unicode's NormalizationTest.txt (the file named by
// the environment variable NORMALIZATION_TEST, when set) come out other than the file says,
// which tells the Unicode version the normaliser follows.

#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include "../../probe.h"

static const char *units_of(NSString *text)
{
    NSMutableString *const units = [NSMutableString string];

    for (NSUInteger at = 0; at < [text length]; at++)
        [units appendFormat:@"%s%04x", at == 0 ? "" : ".", [text characterAtIndex:at]];
    return [units UTF8String];
}

static NSString *form_of(NSString *text, int form)
{
    switch (form) {
    case 0:
        return [text precomposedStringWithCanonicalMapping];
    case 1:
        return [text decomposedStringWithCanonicalMapping];
    case 2:
        return [text precomposedStringWithCompatibilityMapping];
    default:
        return [text decomposedStringWithCompatibilityMapping];
    }
}

static const char *const form_names[] = {"c", "d", "kc", "kd"};

// The same through CoreFoundation's own function, which may differ from the methods.
static NSString *cf_form_of(NSString *text, int form)
{
    static const CFStringNormalizationForm forms[] = {
        kCFStringNormalizationFormC, kCFStringNormalizationFormD, kCFStringNormalizationFormKC,
        kCFStringNormalizationFormKD};
    NSMutableString *const changed = [NSMutableString stringWithString:text];

    CFStringNormalize((CFMutableStringRef)changed, forms[form]);
    return changed;
}

static void one(const char *check, const char *kind, NSString *text)
{
    for (int form = 0; form < 4; form++) {
        NSString *const result = form_of(text, form);

        probe_note(check, "kind=%s form=%s units=%s result=%s same-object=%d class=%s", kind,
                   form_names[form], units_of(text), units_of(result), result == text,
                   class_getName(object_getClass(result)));
    }
}

static NSString *field(const char **at)
{
    unichar units[64];
    NSUInteger count = 0;
    const char *p = *at;

    for (;;) {
        char *end;
        unsigned long const point = strtoul(p, &end, 16);

        if (end == p || point > 0x10ffff || count + 2 > 64)
            return nil;
        if (point >= 0x10000) {
            units[count++] = (unichar)(0xd800 + ((point - 0x10000) >> 10));
            units[count++] = (unichar)(0xdc00 + ((point - 0x10000) & 0x3ff));
        }
        else
            units[count++] = (unichar)point;
        p = end;
        if (*p == ';')
            break;
        if (*p != ' ')
            return nil;
    }
    *at = p + 1;
    return [NSString stringWithCharacters:units length:count];
}

static void data(const char *path)
{
    FILE *const file = fopen(path, "r");
    char line[1024];
    int lines = 0, wrong = 0, cf_wrong = 0;

    if (file == NULL) {
        probe_note("data", "file=unreadable");
        return;
    }
    while (fgets(line, sizeof line, file) != NULL) {
        @autoreleasepool {
            const char *at = line;
            NSString *c[5] = {nil, nil, nil, nil, nil};
            BOOL read = line[0] != '#' && line[0] != '@' && line[0] != '\n';

            if (line[0] == '#' && lines == 0)
                probe_note("data", "header=%.40s", line + 2);
            for (int i = 0; i < 5 && read; i++)
                read = (c[i] = field(&at)) != nil;
            if (read) {
                lines++;
                for (int i = 0; i < 5; i++) {
                    NSString *const expected[] = {c[i < 3 ? 1 : 3], c[i < 3 ? 2 : 4], c[3], c[4]};

                    for (int form = 0; form < 4; form++) {
                        NSString *const result = form_of(c[i], form);

                        if (![result isEqualToString:expected[form]] && wrong++ < 400)
                            probe_note("data", "differs form=%s column=%d units=%s result=%s",
                                       form_names[form], i + 1, units_of(c[i]), units_of(result));
                        NSString *const by_cf = cf_form_of(c[i], form);

                        if (![by_cf isEqualToString:expected[form]] && cf_wrong++ < 400)
                            probe_note("data", "cf-differs form=%s column=%d units=%s result=%s",
                                       form_names[form], i + 1, units_of(c[i]), units_of(by_cf));
                    }
                }
            }
        }
    }
    fclose(file);
    probe_note("data", "lines=%d differing=%d cf-differing=%d", lines, wrong, cf_wrong);
}

// The time to take n composed letters apart, by the method and by CFStringNormalize: whether
// either grows faster than the text.
static void timing(NSUInteger count)
{
    unichar *const units = malloc(count * sizeof(unichar));
    NSString *text;
    NSMutableString *changing;
    CFAbsoluteTime start, method, function;

    for (NSUInteger i = 0; i < count; i++)
        units[i] = 0x00e9;
    text = [NSString stringWithCharacters:units length:count];
    free(units);
    start = CFAbsoluteTimeGetCurrent();
    (void)[[text decomposedStringWithCanonicalMapping] length];
    method = CFAbsoluteTimeGetCurrent() - start;
    changing = [NSMutableString stringWithString:text];
    start = CFAbsoluteTimeGetCurrent();
    CFStringNormalize((CFMutableStringRef)changing, kCFStringNormalizationFormD);
    function = CFAbsoluteTimeGetCurrent() - start;
    probe_note("timing", "letters=%lu method-microseconds=%.0f function-microseconds=%.0f",
               (unsigned long)count, method * 1e6, function * 1e6);
}

int main(void)
{
    @autoreleasepool {
        static const unichar composed[] = {0x00e9, 0xfb01}, apart[] = {'e', 0x0301, 'f', 'i'};
        static const unichar lone[] = {0xd800, 0x00e9, 0xdc00, 'e', 0x0301, 0xdbff};
        static const unichar high_only[] = {0xd800}, low_only[] = {0xdc00};
        static const unichar swapped[] = {0xdc00, 0xd800, 0x00e9};
        NSString *const made = [NSString stringWithCharacters:composed length:2];
        const char *const path = getenv("NORMALIZATION_TEST");

        // A string that is normal in every form, of each kind of string.
        one("normal-already", "constant", @"plain text");
        one("normal-already", "constant-empty", @"");
        one("normal-already", "made-ascii",
            [NSString stringWithFormat:@"%@ %d and a tail that is long", @"plain", 12]);
        one("normal-already", "tagged", [NSString stringWithFormat:@"%d", 12]);
        one("normal-already", "mutable", [NSMutableString stringWithString:@"plain text"]);
        // Normal in the composed forms only, and in the decomposed forms only.
        one("normal-in-some", "composed", [NSString stringWithCharacters:composed length:1]);
        one("normal-in-some", "decomposed", [NSString stringWithCharacters:apart length:2]);
        one("normal-in-some", "ligature", made);
        // Surrogates that stand alone.
        one("surrogates", "mixed", [NSString stringWithCharacters:lone length:6]);
        one("surrogates", "high-only", [NSString stringWithCharacters:high_only length:1]);
        one("surrogates", "low-only", [NSString stringWithCharacters:low_only length:1]);
        one("surrogates", "swapped", [NSString stringWithCharacters:swapped length:3]);
        // The alarm of the probe ends a run that takes too long; the lines before it stay.
        timing(10000);
        timing(100000);
        timing(1000000);
        if (path != NULL)
            data(path);
        else
            probe_note("data", "file=not-given");
    }
    return 0;
}
