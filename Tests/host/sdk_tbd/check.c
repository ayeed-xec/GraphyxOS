// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <stdio.h>
#include <stdlib.h>

#include "tbd.h"

static int checks;
static int failed;

static void check(bool good, const char *what)
{
    checks++;
    if (!good) {
        failed++;
        printf("sdk_tbd: FAILED %s\n", what);
    }
}

static char *read_file(const char *path, size_t *size)
{
    FILE *file = fopen(path, "r");
    char *data = malloc(65536);

    if (file == NULL || data == NULL) {
        fprintf(stderr, "sdk_tbd: cannot read %s\n", path);
        exit(1);
    }
    *size = fread(data, 1, 65535, file);
    data[*size] = '\0';
    fclose(file);
    return data;
}

// Every value as one line, so a check can name it.
struct trace {
    char text[16384];
    size_t used;
};

static void record(void *context, const struct tbd_value *value)
{
    struct trace *trace = context;
    int const length =
        snprintf(trace->text + trace->used, sizeof(trace->text) - trace->used, "%s|%s|%s|%s\n",
                 value->section, value->key, value->targets, value->text);

    if (length < 0 || (size_t)length >= sizeof(trace->text) - trace->used) {
        fprintf(stderr, "sdk_tbd: the trace is full\n");
        exit(1);
    }
    trace->used += (size_t)length;
}

static enum tbd_result read_text(const char *text, struct trace *trace)
{
    *trace = (struct trace){.used = 0};
    return tbd_read(text, strlen(text), record, trace);
}

static void count(void *context, const struct tbd_value *value)
{
    (void)value;
    ++*(unsigned *)context;
}

static void check_reader(const char *data, size_t size)
{
    struct trace trace = {.used = 0};

    check(tbd_read(data, size, record, &trace) == TBD_OK, "the umbrella file is read");
    static const char *const lines[] = {
        "install-name|install-name||/usr/lib/libSystem.B.dylib\n",
        "current-version|current-version||1356\n",
        "reexported-libraries|libraries|x86_64-macos,arm64e-macos|/usr/lib/system/libdyld.dylib\n",
        ("reexported-libraries|libraries|x86_64-macos,arm64e-macos|"
         "/usr/lib/system/libsystem_pthread.dylib\n"),
        "exports|symbols|x86_64-macos|$ld$hide$os10.4$_one\n",
        "exports|symbols|x86_64-macos|_two\n",
        "parent-umbrella|umbrella|x86_64-macos,arm64e-macos|System\n",
        "exports|symbols|x86_64-macos|____chkstk_darwin\n",
        "exports|symbols|arm64e-macos|___chkstk_darwin\n",
        "exports|weak-symbols|arm64e-macos|_weak\n",
        "exports|objc-classes|arm64e-macos|Thing\n",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        check(strstr(trace.text, lines[i]) != NULL, lines[i]);

    // A file cut at any byte ends without reading past it (address sanitizer).
    for (size_t cut = 0; cut < size; cut++) {
        char *part = malloc(cut > 0 ? cut : 1);
        unsigned values = 0;
        if (part == NULL)
            exit(1);
        memcpy(part, data, cut);
        (void)tbd_read(part, cut, count, &values);
        free(part);
    }
    check(true, "a cut file ends");
}

static void check_refusals(void)
{
    struct trace trace;
    char text[2048];

    check(read_text("", &trace) == TBD_NOT_V4, "an empty file");
    check(read_text("{\n \"tapi_tbd_version\": 5\n}\n", &trace) == TBD_NOT_V4, "version 5");
    check(read_text("--- !tapi-tbd-v3\narchs: [ x86_64 ]\n", &trace) == TBD_NOT_V4, "version 3");
    check(read_text("--- !tapi-tbd\ntbd-version: 6\n", &trace) == TBD_NOT_V4, "version 6");
    check(read_text("--- !tapi-tbd\ninstall-name: a\n", &trace) == TBD_NOT_V4, "no version");
    check(read_text("--- !tapi-tbd\ntbd-version: 4\nexports:\n  - targets: [ a\n", &trace) ==
              TBD_MALFORMED,
          "a list without an end");
    check(read_text("--- !tapi-tbd\ntbd-version: 4\ninstall-name: 'a\n", &trace) == TBD_MALFORMED,
          "a quote without an end");
    check(read_text("--- !tapi-tbd\ntbd-version: 4\nno key\n", &trace) == TBD_MALFORMED,
          "a line without a key");
    snprintf(text, sizeof(text), "--- !tapi-tbd\ntbd-version: 4\ninstall-name: %0600d\n", 1);
    check(read_text(text, &trace) == TBD_MALFORMED, "a value that is too long");
}

static void check_names(void)
{
    char path[64];
    struct tbd_value value = {"exports", "objc-classes", "", "Thing"};

    check(tbd_is_symbol(&value, "_OBJC_CLASS_$_Thing"), "a class by its symbol");
    check(tbd_is_symbol(&value, "_OBJC_METACLASS_$_Thing"), "a metaclass by its symbol");
    check(!tbd_is_symbol(&value, "Thing"), "a class is not a plain symbol");
    value = (struct tbd_value){"undefineds", "symbols", "", "_x"};
    check(!tbd_is_symbol(&value, "_x"), "an undefined symbol is not exported");
    check(tbd_path("/usr/lib/libz.1.dylib", path, sizeof(path)) &&
              strcmp(path, "/usr/lib/libz.1.tbd") == 0,
          "the stub of a library");
    check(tbd_path("/S/F.framework/Versions/A/F", path, sizeof(path)) &&
              strcmp(path, "/S/F.framework/Versions/A/F.tbd") == 0,
          "the stub of a framework");
    check(!tbd_path("/usr/lib/libz.1.dylib", path, 10), "a path that does not fit");
}

static void check_probe(const char *output)
{
    static const char *const lines[] = {
        "sdk version=26.4 build=25X1 wanted=26.5 match=no\n",
        "library name=/usr/lib/libSystem.B.dylib file=own current=1356 compatibility=unstated\n",
        ("reexport library=/usr/lib/system/libdyld.dylib of=/usr/lib/libSystem.B.dylib "
         "targets=x86_64-macos,arm64e-macos\n"),
        "library name=/usr/lib/system/libdyld.dylib file=umbrella current=0 compatibility=0\n",
        ("library name=/usr/lib/system/libsystem_pthread.dylib file=umbrella current=539.100.4 "
         "compatibility=unstated\n"),
        "library name=/usr/lib/liblzma.5.dylib not in the SDK\n",
        ("symbol name=___chkstk_darwin asked=/usr/lib/libSystem.B.dylib listed=yes "
         "in=/usr/lib/system/libsystem_pthread.dylib section=exports kind=symbols "
         "targets=x86_64-macos\n"),
        ("symbol name=___chkstk_darwin asked=/usr/lib/libSystem.B.dylib listed=yes "
         "in=/usr/lib/system/libsystem_pthread.dylib section=exports kind=symbols "
         "targets=arm64e-macos\n"),
        ("symbol name=____chkstk_darwin asked=/usr/lib/libSystem.B.dylib listed=yes "
         "in=/usr/lib/system/libsystem_pthread.dylib section=exports kind=symbols "
         "targets=x86_64-macos\n"),
        "symbol name=_thread_chkstk_darwin asked=/usr/lib/libSystem.B.dylib listed=no\n",
    };

    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        check(strstr(output, lines[i]) != NULL, lines[i]);
    check(strstr(output, "_two") == NULL && strstr(output, "_dlopen") == NULL,
          "nothing that was not asked for");
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: check <umbrella.tbd> <output of the probe>\n");
        return 1;
    }
    size_t size;
    char *data = read_file(argv[1], &size);
    check_reader(data, size);
    free(data);
    check_refusals();
    check_names();
    data = read_file(argv[2], &size);
    check_probe(data);
    free(data);
    printf("sdk_tbd: %d checks, %d failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
