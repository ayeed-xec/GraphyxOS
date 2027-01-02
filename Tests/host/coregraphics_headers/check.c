// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Compares what the headers declare with Docs/spec/CoreGraphics-exports.md: the names of every
// phase but 11, no more and no fewer, each of the right kind and in the right header. The
// declarations are read from the preprocessed CoreGraphics.h, so they are what a program sees.
//
// usage: check <CoreGraphics-exports.md> <preprocessed file>

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LIMIT = 2048, TEXT = 128, WINDOWS_PHASE = 11 };

struct name {
    char text[TEXT];
    bool data;
    // A listed name: the headers of its section. A declared one: its header.
    char where[256];
};

struct names {
    struct name items[LIMIT];
    size_t count;
};

static struct names listed, declared, internal;
static int checks, failed;

// Listed, and not in Apple's documentation: no signature to declare it with.
static const char *const undocumented[] = {"CGImageCreateWithEDRHeadroom"};

// The table "Headers" of CoreGraphics.md gives this one a header of its own, and the list has it
// with the other conversions.
static const char own_header[] = "CGConvertColorDataWithFormat";

static void die(const char *message, const char *detail)
{
    fprintf(stderr, "error: %s: %s\n", message, detail);
    exit(1);
}

static void check(bool ok, const char *what)
{
    checks++;
    if (!ok) {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static char *read_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        die("cannot open", path);
    size_t size = 0, room = 1 << 16;
    char *text = malloc(room + 1);
    size_t got;
    while (text && (got = fread(text + size, 1, room - size, file)) > 0) {
        size += got;
        if (size == room) {
            room *= 2;
            text = realloc(text, room + 1);
        }
    }
    if (!text)
        die("no memory for", path);
    fclose(file);
    text[size] = 0;
    return text;
}

static const struct name *find(const struct names *set, const char *text)
{
    for (size_t i = 0; i < set->count; i++)
        if (strcmp(set->items[i].text, text) == 0)
            return &set->items[i];
    return NULL;
}

static void add(struct names *set, const char *text, size_t length, bool data, const char *where)
{
    if (set->count == LIMIT || length >= TEXT)
        die("too many names, or one too long", text);
    struct name *name = &set->items[set->count++];
    memcpy(name->text, text, length);
    name->text[length] = 0;
    name->data = data;
    snprintf(name->where, sizeof(name->where), "%s", where);
}

// A section starts with "### `CGPath.h` — phase 1". Its names are in backquotes, in paragraphs that
// start with "Functions:" or "Data:"; other paragraphs are text.
static void read_list(char *text)
{
    char *line = strstr(text, "\n## By header");
    if (!line)
        die("the list has no section", "By header");
    char heading[256] = "";
    long phase = 0;
    enum { PROSE, FUNCTIONS, DATA } paragraph = PROSE;
    for (char *next; line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        if (!*line)
            paragraph = PROSE;
        if (strncmp(line, "Functions:", 10) == 0)
            paragraph = FUNCTIONS;
        if (strncmp(line, "Data:", 5) == 0)
            paragraph = DATA;
        if (strncmp(line, "### ", 4) == 0) {
            const char *number = strstr(line, "phase ");
            if (!number)
                die("a section without a phase", line);
            phase = strtol(number + 6, NULL, 10);
            snprintf(heading, sizeof(heading), "%s", line);
        }
        if (phase == WINDOWS_PHASE || paragraph == PROSE)
            continue;
        for (char *start = strchr(line, '`'); start; start = strchr(start, '`')) {
            char *end = strchr(++start, '`');
            if (!end)
                die("an open backquote", line);
            add(&listed, start, (size_t)(end - start), paragraph == DATA, heading);
            start = end + 1;
        }
    }
}

struct token {
    const char *text;
    size_t length;
};

static bool is(struct token token, const char *text)
{
    return token.length == strlen(text) && memcmp(token.text, text, token.length) == 0;
}

static bool is_word(struct token token)
{
    return isalpha((unsigned char)token.text[0]) || token.text[0] == '_';
}

// One declaration at file scope, without its attributes.
static void classify(const struct token *all, size_t count, const char *header)
{
    static struct token kept[4096];
    size_t n = 0;
    bool visible = false;
    for (size_t i = 0; i < count; i++) {
        if (!is(all[i], "__attribute__")) {
            kept[n++] = all[i];
            continue;
        }
        int depth = 0;
        do {
            i++;
            depth += is(all[i], "(") - is(all[i], ")");
            visible = visible || is(all[i], "visibility");
        } while (depth > 0);
    }
    if (n == 0 || is(kept[0], "typedef") || is(kept[0], "enum") || is(kept[0], "struct"))
        return;

    // A function's name is the first word before a parenthesis, a variable's the last word.
    const struct token *name = NULL;
    bool data = true;
    for (size_t i = 0; i + 1 < n && data; i++) {
        if (is_word(kept[i]) && is(kept[i + 1], "(")) {
            name = &kept[i];
            data = false;
        }
    }
    for (size_t i = 0; i < n && data && !is(kept[i], "="); i++)
        if (is_word(kept[i]))
            name = &kept[i];
    if (!name)
        die("a declaration without a name in", header);
    if (is(kept[0], "static")) {
        add(&internal, name->text, name->length, data, header);
        return;
    }
    add(&declared, name->text, name->length, data, header);
    if (!is(kept[0], "extern") || !visible) {
        printf("%s is not declared with CG_EXTERN\n", declared.items[declared.count - 1].text);
        failed++;
    }
}

static void read_declarations(char *text)
{
    static struct token tokens[4096];
    size_t count = 0;
    int depth = 0;
    char header[256] = "";
    bool line_start = true;
    for (char *at = text; *at;) {
        if (*at == '#' && line_start) {
            // # 12 "/path/CoreGraphics/CGPath.h" 1, or a pragma, which says nothing here.
            char *end = strchr(at, '\n');
            if (!end)
                break;
            *end = 0;
            char *path = strchr(at, '"');
            if (path && at[1] == ' ') {
                char *close = strchr(path + 1, '"');
                if (close)
                    *close = 0;
                char *folder = strstr(path, "/CoreGraphics/CG");
                snprintf(header, sizeof(header), "%s", folder ? folder + 14 : "");
            }
            at = end + 1;
            continue;
        }
        if (isspace((unsigned char)*at)) {
            line_start = *at++ == '\n';
            continue;
        }
        line_start = false;
        struct token token = {at, 1};
        if (isalnum((unsigned char)*at) || *at == '_') {
            while (isalnum((unsigned char)at[token.length]) || at[token.length] == '_')
                token.length++;
        }
        else if (*at == '"') {
            while (at[token.length] != '"')
                token.length += at[token.length] == '\\' ? 2 : 1;
            token.length++;
        }
        at += token.length;
        if (!header[0])
            continue;
        if (is(token, ";") && depth == 0) {
            classify(tokens, count, header);
            count = 0;
            continue;
        }
        depth += is(token, "(") || is(token, "{") || is(token, "[");
        depth -= is(token, ")") || is(token, "}") || is(token, "]");
        if (count == sizeof(tokens) / sizeof(tokens[0]))
            die("a declaration that does not end in", header);
        tokens[count++] = token;
        // An inline function ends with its body and no semicolon.
        if (is(token, "}") && depth == 0 && is(tokens[0], "static")) {
            classify(tokens, count, header);
            count = 0;
        }
    }
    check(count == 0 && depth == 0, "every declaration is closed");
}

static bool is_undocumented(const char *text)
{
    for (size_t i = 0; i < sizeof(undocumented) / sizeof(undocumented[0]); i++)
        if (strcmp(undocumented[i], text) == 0)
            return true;
    return false;
}

static void compare(void)
{
    bool complete = true, known = true, kind = true, place = true, once = true, apart = true;
    for (size_t i = 0; i < listed.count; i++) {
        const struct name *name = &listed.items[i];
        if (find(&declared, name->text) ? is_undocumented(name->text)
                                        : !is_undocumented(name->text)) {
            complete = false;
            printf("%s: listed, and %s\n", name->text,
                   is_undocumented(name->text) ? "declared although this test calls it undocumented"
                                               : "not declared");
        }
        if (find(&listed, name->text) != name) {
            once = false;
            printf("%s: listed twice\n", name->text);
        }
    }
    for (size_t i = 0; i < declared.count; i++) {
        const struct name *name = &declared.items[i];
        const struct name *entry = find(&listed, name->text);
        if (find(&declared, name->text) != name) {
            once = false;
            printf("%s: declared twice\n", name->text);
        }
        if (!entry) {
            known = false;
            printf("%s: declared in %s and not listed\n", name->text, name->where);
            continue;
        }
        if (entry->data != name->data) {
            kind = false;
            printf("%s: a function in one place and data in the other\n", name->text);
        }
        char quoted[300];
        snprintf(quoted, sizeof(quoted), "`%s`", name->where);
        if (!strstr(entry->where, quoted) &&
            !(strcmp(name->text, own_header) == 0 &&
              strncmp(name->where, own_header, strlen(own_header)) == 0)) {
            place = false;
            printf("%s: declared in %s, listed under %s\n", name->text, name->where, entry->where);
        }
    }
    for (size_t i = 0; i < internal.count; i++) {
        if (find(&listed, internal.items[i].text)) {
            apart = false;
            printf("%s: listed as an export and defined in a header\n", internal.items[i].text);
        }
    }
    check(listed.count > 500 && declared.count > 500, "both sides were read");
    check(complete, "every listed name is declared");
    check(known, "every declared name is listed");
    check(once, "no name is there twice");
    check(kind, "functions are functions and data is data");
    check(place, "every name is in its header");
    check(apart, "no export has an inline copy");
}

int main(int argc, char **argv)
{
    if (argc != 3)
        die("usage", "check <CoreGraphics-exports.md> <preprocessed file>");
    char *list = read_file(argv[1]);
    char *source = read_file(argv[2]);
    read_list(list);
    read_declarations(source);
    check(failed == 0, "every export is declared with CG_EXTERN");
    compare();
    printf("names: %zu listed, %zu declared, %zu defined in headers\n", listed.count,
           declared.count, internal.count);
    free(list);
    free(source);
    printf("declarations: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
