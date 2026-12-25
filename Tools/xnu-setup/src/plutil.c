// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * plutil: check and convert property lists. This is the part of Apple's
 * plutil(1) that xnu's build uses (config/Makefile, makedefs/MakeInc.kernel),
 * implemented from the published formats:
 *
 *   plutil -lint [-s] <file> ...
 *       Parse each file. Prints "<file>: OK", or the error; -s keeps quiet
 *       about the files that are fine.
 *
 *   plutil -convert xml1|binary1 [-s] [-o <out>] <file> ...
 *       Rewrite each file in the format named, in place, or into <out>
 *       ("-" is standard output). The input may be in either format.
 *
 *   plutil -extract <keypath> raw [-n] [-o <out>] <file>
 *       Print the value at a dot-separated path of dictionary keys and array
 *       indices: a string as it is, a number in decimal, a boolean as "true"
 *       or "false", a date in ISO 8601, data in base64, an array as its
 *       length and a dictionary as its keys, one per line. -n leaves out the
 *       final newline.
 *
 * Exit status 0 when every file was handled, 1 otherwise. A file is replaced
 * by writing a temporary beside it and renaming that over it, so a failed or
 * interrupted conversion leaves the original.
 *
 * Not implemented, and refused by name: the json, swift and objc formats,
 * -extract to anything but raw, and the editing commands (-insert, -replace,
 * -remove) and -p.
 */

#include "plist.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static jmp_buf failure;
static char failure_message[512];

void plist_fail(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(failure_message, sizeof(failure_message), format, args);
    va_end(args);
    longjmp(failure, 1);
}

__attribute__((noreturn)) static void usage(void)
{
    fputs("usage: plutil -lint [-s] <file> ...\n"
          "       plutil -convert xml1|binary1 [-s] [-o <out>] <file> ...\n"
          "       plutil -extract <keypath> raw [-n] [-o <out>] <file>\n",
          stderr);
    exit(1);
}

static struct buffer read_file(const char *path)
{
    struct buffer content = {0};
    int fd = strcmp(path, "-") == 0 ? STDIN_FILENO : open(path, O_RDONLY);
    if (fd < 0) {
        plist_fail("cannot open: %s", strerror(errno));
    }
    static uint8_t chunk[1 << 16];
    for (;;) {
        ssize_t got = read(fd, chunk, sizeof(chunk));
        if (got < 0) {
            int saved = errno;
            if (fd != STDIN_FILENO) {
                close(fd);
            }
            plist_fail("cannot read: %s", strerror(saved));
        }
        if (got == 0) {
            break;
        }
        buffer_put(&content, chunk, (size_t)got);
    }
    if (fd != STDIN_FILENO) {
        close(fd);
    }
    return content;
}

static struct plist *parse(const struct buffer *content)
{
    if (plist_is_binary(content->data, content->size)) {
        return plist_read_binary(content->data, content->size);
    }
    return plist_read_xml(content->data, content->size);
}

/* False, with errno set, when the content could not all be written. */
static bool write_all(int fd, const struct buffer *content)
{
    size_t done = 0;
    while (done < content->size) {
        ssize_t put = write(fd, content->data + done, content->size - done);
        if (put < 0) {
            return false;
        }
        done += (size_t)put;
    }
    return true;
}

/* Replaces `path` with the content, keeping the permission bits of the file
 * that was there (or of `like`, when the output is a new file). */
static void write_file(const char *path, const struct buffer *content, const char *like)
{
    if (strcmp(path, "-") == 0) {
        if (!write_all(STDOUT_FILENO, content)) {
            plist_fail("cannot write standard output: %s", strerror(errno));
        }
        return;
    }
    struct stat st;
    mode_t mode = 0644;
    if (stat(path, &st) == 0) {
        if (!S_ISREG(st.st_mode)) {
            /* A device or a pipe: write into it, there is nothing to replace. */
            int fd = open(path, O_WRONLY);
            if (fd < 0 || !write_all(fd, content)) {
                int saved = errno;
                if (fd >= 0) {
                    close(fd);
                }
                plist_fail("cannot write %s: %s", path, strerror(saved));
            }
            close(fd);
            return;
        }
        mode = st.st_mode & 07777;
    }
    else if (like != NULL && stat(like, &st) == 0) {
        mode = st.st_mode & 07777;
    }
    char temporary[PATH_MAX];
    int n = snprintf(temporary, sizeof(temporary), "%s.XXXXXX", path);
    if (n < 0 || (size_t)n >= sizeof(temporary)) {
        plist_fail("path too long: %s", path);
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        plist_fail("cannot create %s: %s", temporary, strerror(errno));
    }
    if (!write_all(fd, content) || fchmod(fd, mode) < 0) {
        int saved = errno;
        close(fd);
        unlink(temporary);
        plist_fail("cannot write %s: %s", temporary, strerror(saved));
    }
    if (close(fd) < 0 || rename(temporary, path) < 0) {
        int saved = errno;
        unlink(temporary);
        plist_fail("cannot write %s: %s", path, strerror(saved));
    }
}

/* One step along a key path. */
static struct plist *descend(struct plist *node, const char *key, size_t key_size)
{
    if (node->kind == PLIST_DICT) {
        struct plist *value = plist_lookup(node, key, key_size);
        if (value == NULL) {
            plist_fail("no value at key \"%.*s\"", (int)key_size, key);
        }
        return value;
    }
    if (node->kind == PLIST_ARRAY) {
        size_t index = 0;
        if (key_size == 0) {
            plist_fail("empty array index in the key path");
        }
        for (size_t i = 0; i < key_size; i++) {
            if (key[i] < '0' || key[i] > '9' || index > (SIZE_MAX - 9) / 10) {
                plist_fail("\"%.*s\" is not an array index", (int)key_size, key);
            }
            index = index * 10 + (size_t)(key[i] - '0');
        }
        if (index >= node->count) {
            plist_fail("index %zu is beyond the %zu elements of the array", index, node->count);
        }
        return node->items[index];
    }
    plist_fail("\"%.*s\" asks inside a value that is neither a dictionary nor an array",
               (int)key_size, key);
}

static void format_raw(const struct plist *node, struct buffer *out)
{
    char text[32];
    switch (node->kind) {
    case PLIST_STRING:
        buffer_put(out, node->bytes, node->size);
        break;
    case PLIST_INTEGER:
        snprintf(text, sizeof(text), "%" PRId64, node->integer);
        buffer_put_text(out, text);
        break;
    case PLIST_REAL:
        plist_format_real(node->real, out);
        break;
    case PLIST_BOOL:
        buffer_put_text(out, node->integer != 0 ? "true" : "false");
        break;
    case PLIST_DATE:
        plist_format_date(node->real, out);
        break;
    case PLIST_DATA:
        plist_format_base64(node->bytes, node->size, out);
        break;
    case PLIST_ARRAY:
        snprintf(text, sizeof(text), "%zu", node->count);
        buffer_put_text(out, text);
        break;
    case PLIST_DICT:
        for (size_t i = 0; i < node->count; i += 2) {
            if (i != 0) {
                buffer_put_byte(out, '\n');
            }
            buffer_put(out, node->items[i]->bytes, node->items[i]->size);
        }
        break;
    }
}

enum command { LINT, CONVERT, EXTRACT };

struct options {
    enum command command;
    bool binary;         /* -convert: the format asked for */
    const char *keypath; /* -extract */
    bool silent;
    bool no_newline;
    const char *output;
};

/* Handles one file; false (with the message printed) when it could not be. */
static bool process(const struct options *options, const char *path)
{
    /* volatile: read after the longjmp that plist_fail makes. */
    const char *volatile shown = strcmp(path, "-") == 0 ? "<stdin>" : path;
    if (setjmp(failure) != 0) {
        fprintf(stderr, "%s: %s\n", shown, failure_message);
        return false;
    }
    struct buffer content = read_file(path);
    struct plist *root = parse(&content);
    struct buffer out = {0};
    switch (options->command) {
    case LINT:
        if (!options->silent) {
            printf("%s: OK\n", shown);
        }
        break;
    case CONVERT:
        if (options->binary) {
            plist_write_binary(root, &out);
        }
        else {
            plist_write_xml(root, &out);
        }
        if (options->output == NULL && strcmp(path, "-") == 0) {
            plist_fail("standard input cannot be converted in place; give -o");
        }
        write_file(options->output != NULL ? options->output : path, &out, path);
        break;
    case EXTRACT: {
        const char *key = options->keypath;
        for (;;) {
            size_t size = strcspn(key, ".");
            root = descend(root, key, size);
            if (key[size] == '\0') {
                break;
            }
            key += size + 1;
        }
        format_raw(root, &out);
        if (!options->no_newline) {
            buffer_put_byte(&out, '\n');
        }
        write_file(options->output != NULL ? options->output : "-", &out, NULL);
        break;
    }
    }
    /* The tree is as large as the file and the process is about to move on
     * or exit; only the two big buffers are worth returning. */
    free(content.data);
    free(out.data);
    return true;
}

int main(int argc, char *argv[])
{
    struct options options = {0};
    int at = 1;
    if (argc < 2) {
        usage();
    }
    if (strcmp(argv[at], "-lint") == 0) {
        options.command = LINT;
        at++;
    }
    else if (strcmp(argv[at], "-convert") == 0) {
        options.command = CONVERT;
        if (argc < at + 2) {
            usage();
        }
        const char *format = argv[at + 1];
        if (strcmp(format, "binary1") == 0) {
            options.binary = true;
        }
        else if (strcmp(format, "xml1") != 0) {
            bool known = strcmp(format, "json") == 0 || strcmp(format, "swift") == 0 ||
                         strcmp(format, "objc") == 0;
            fprintf(stderr, "plutil: %s format \"%s\"; this plutil converts to xml1 and binary1\n",
                    known ? "unsupported" : "unknown", format);
            return 1;
        }
        at += 2;
    }
    else if (strcmp(argv[at], "-extract") == 0) {
        options.command = EXTRACT;
        if (argc < at + 3) {
            usage();
        }
        options.keypath = argv[at + 1];
        if (strcmp(argv[at + 2], "raw") != 0) {
            fprintf(stderr, "plutil: -extract to \"%s\" is not supported; only raw is\n",
                    argv[at + 2]);
            return 1;
        }
        at += 3;
    }
    else if (strcmp(argv[at], "-help") == 0) {
        usage();
    }
    else {
        fprintf(stderr, "plutil: unsupported command \"%s\"\n", argv[at]);
        usage();
    }

    const char **files = calloc((size_t)argc, sizeof(*files));
    if (files == NULL) {
        fputs("plutil: out of memory\n", stderr);
        return 1;
    }
    int file_count = 0;
    bool only_files = false;
    for (; at < argc; at++) {
        const char *arg = argv[at];
        if (only_files || arg[0] != '-' || arg[1] == '\0') {
            files[file_count++] = arg;
        }
        else if (strcmp(arg, "--") == 0) {
            only_files = true;
        }
        else if (strcmp(arg, "-s") == 0) {
            options.silent = true;
        }
        else if (strcmp(arg, "-n") == 0 && options.command == EXTRACT) {
            options.no_newline = true;
        }
        else if (strcmp(arg, "-o") == 0 && options.command != LINT) {
            if (++at == argc) {
                usage();
            }
            options.output = argv[at];
        }
        else {
            fprintf(stderr, "plutil: unsupported option \"%s\"\n", arg);
            usage();
        }
    }
    if (file_count == 0) {
        fputs("plutil: no files specified\n", stderr);
        return 1;
    }
    if (file_count > 1 && (options.output != NULL || options.command == EXTRACT)) {
        fputs("plutil: one output cannot hold several files; give one file\n", stderr);
        return 1;
    }

    bool ok = true;
    for (int i = 0; i < file_count; i++) {
        if (!process(&options, files[i])) {
            ok = false;
        }
    }
    if (fflush(stdout) != 0) {
        ok = false;
    }
    return ok ? 0 : 1;
}
