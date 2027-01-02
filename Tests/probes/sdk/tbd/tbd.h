// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A reader for the text stubs (.tbd) of an SDK, version 4 of the format: YAML
// documents, one for each library, where the file of an umbrella library holds
// the documents of its parts too. It reads only the forms the format has:
// "key: value" lines, "- key: value" list items, and "[ a, b ]" lists that may
// run over several lines. The values are handed to a callback as they come, so
// nothing is stored.
//
// Plain C without a header of macOS: Tests/host/sdk_tbd runs it on the build host.

#ifndef TBD_H
#define TBD_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum { TBD_TEXT = 512, TBD_TARGETS = 1024 };

struct tbd_value {
    const char *section; // the top-level key the value is under
    const char *key;     // its own key; the same as section for a top-level value
    const char *targets; // of the list item it is in, separated by commas; "" outside one
    const char *text;
};

// Called for each value, and with key "---" at the start of each document.
typedef void tbd_visitor(void *context, const struct tbd_value *value);

enum tbd_result {
    TBD_OK,
    TBD_NOT_V4,   // not a version 4 stub: nothing in it is to be trusted
    TBD_MALFORMED // a form this reader does not know, or a value that is too long
};

struct tbd_reader {
    const char *at;
    const char *end;
};

static inline bool tbd_is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static inline void tbd_skip_line(struct tbd_reader *r)
{
    while (r->at < r->end && *r->at != '\n')
        r->at++;
    if (r->at < r->end)
        r->at++;
}

// One scalar, quoted or plain. In a list a plain one ends at a comma or bracket.
static inline bool tbd_scalar(struct tbd_reader *r, bool in_list, char text[static TBD_TEXT])
{
    size_t length = 0;
    char quote = 0;

    if (r->at < r->end && (*r->at == '\'' || *r->at == '"'))
        quote = *r->at++;
    for (; r->at < r->end; r->at++) {
        char c = *r->at;
        if (c == '\n')
            break;
        if (quote != 0 && c == quote)
            break;
        if (quote == 0 && in_list && (c == ',' || c == ']' || tbd_is_blank(c)))
            break;
        if (length + 1 >= TBD_TEXT)
            return false;
        text[length++] = c;
    }
    if (quote != 0) {
        if (r->at >= r->end || *r->at != quote)
            return false;
        r->at++;
    }
    else {
        while (length > 0 && tbd_is_blank(text[length - 1]))
            length--;
    }
    text[length] = '\0';
    return length > 0;
}

static inline bool tbd_append_target(char targets[static TBD_TARGETS], const char *text)
{
    size_t used = strlen(targets);
    size_t more = strlen(text);

    if (used + more + 2 > TBD_TARGETS)
        return false;
    if (used > 0)
        targets[used++] = ',';
    memcpy(targets + used, text, more + 1);
    return true;
}

static inline enum tbd_result tbd_read(const char *data, size_t size, tbd_visitor *visit,
                                       void *context)
{
    struct tbd_reader r = {data, data + size};
    char section[TBD_TEXT] = "";
    char key[TBD_TEXT] = "";
    char text[TBD_TEXT];
    char targets[TBD_TARGETS] = "";
    bool in_document = false;
    bool version_seen = false;

    while (r.at < r.end) {
        size_t const left = (size_t)(r.end - r.at);
        if (left >= 3 && memcmp(r.at, "---", 3) == 0) {
            static char const tag[] = "--- !tapi-tbd";
            size_t const length = sizeof(tag) - 1;
            if (left <= length || memcmp(r.at, tag, length) != 0 ||
                (r.at[length] != '\n' && !tbd_is_blank(r.at[length])))
                return TBD_NOT_V4;
            if (in_document && !version_seen)
                return TBD_NOT_V4;
            in_document = true;
            version_seen = false;
            section[0] = targets[0] = '\0';
            visit(context, &(struct tbd_value){"---", "---", "", ""});
            tbd_skip_line(&r);
            continue;
        }
        if (left >= 3 && memcmp(r.at, "...", 3) == 0) {
            tbd_skip_line(&r);
            continue;
        }

        bool indented = false;
        bool item = false;
        while (r.at < r.end && tbd_is_blank(*r.at)) {
            indented = true;
            r.at++;
        }
        if (r.at < r.end && (*r.at == '\n' || *r.at == '#')) {
            tbd_skip_line(&r);
            continue;
        }
        if (r.at >= r.end)
            break;
        if (!in_document)
            return TBD_NOT_V4;
        if (*r.at == '-') {
            item = true;
            r.at++;
            while (r.at < r.end && tbd_is_blank(*r.at))
                r.at++;
        }

        size_t length = 0;
        while (r.at < r.end && ((*r.at >= 'a' && *r.at <= 'z') || *r.at == '-')) {
            if (length + 1 >= TBD_TEXT)
                return TBD_MALFORMED;
            key[length++] = *r.at++;
        }
        key[length] = '\0';
        if (length == 0 || r.at >= r.end || *r.at != ':')
            return TBD_MALFORMED;
        r.at++;
        if (!indented && !item) {
            memcpy(section, key, length + 1);
            targets[0] = '\0';
        }
        else if (item) {
            targets[0] = '\0';
        }
        while (r.at < r.end && tbd_is_blank(*r.at))
            r.at++;
        if (r.at >= r.end || *r.at == '\n')
            continue; // the values are in the items below

        // The targets of an item come first in it and belong to its other keys.
        bool const names_targets = strcmp(key, "targets") == 0 && strcmp(section, "targets") != 0;
        struct tbd_value value = {section, key, targets, text};
        if (*r.at != '[') {
            if (!tbd_scalar(&r, false, text))
                return TBD_MALFORMED;
            if (strcmp(section, "tbd-version") == 0) {
                if (strcmp(text, "4") != 0)
                    return TBD_NOT_V4;
                version_seen = true;
            }
            visit(context, &value);
            tbd_skip_line(&r);
            continue;
        }
        r.at++;
        for (;;) {
            while (r.at < r.end && (tbd_is_blank(*r.at) || *r.at == '\n' || *r.at == ','))
                r.at++;
            if (r.at >= r.end)
                return TBD_MALFORMED;
            if (*r.at == ']')
                break;
            if (!tbd_scalar(&r, true, text))
                return TBD_MALFORMED;
            if (names_targets) {
                if (!tbd_append_target(targets, text))
                    return TBD_MALFORMED;
            }
            else {
                visit(context, &value);
            }
        }
        tbd_skip_line(&r);
    }
    return in_document && version_seen ? TBD_OK : TBD_NOT_V4;
}

// Whether a value of an "exports" or "reexports" item is the symbol, written as
// the linker sees it. The format lists Objective-C classes, exception types and
// instance variables by their names without the prefix.
static inline bool tbd_is_symbol(const struct tbd_value *value, const char *symbol)
{
    static const struct {
        const char *key;
        const char *prefix;
    } kinds[] = {
        {"symbols", ""},
        {"weak-symbols", ""},
        {"thread-local-symbols", ""},
        {"objc-classes", "_OBJC_CLASS_$_"},
        {"objc-classes", "_OBJC_METACLASS_$_"},
        {"objc-eh-types", "_OBJC_EHTYPE_$_"},
        {"objc-ivars", "_OBJC_IVAR_$_"},
    };

    if (strcmp(value->section, "exports") != 0 && strcmp(value->section, "reexports") != 0)
        return false;
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        size_t const length = strlen(kinds[i].prefix);
        if (strcmp(value->key, kinds[i].key) == 0 &&
            strncmp(symbol, kinds[i].prefix, length) == 0 &&
            strcmp(symbol + length, value->text) == 0)
            return true;
    }
    return false;
}

// The stub of an install name, relative to the SDK: the name with ".tbd" for
// ".dylib", or with ".tbd" added for a framework.
static inline bool tbd_path(const char *install_name, char *path, size_t size)
{
    static char const suffix[] = ".dylib";
    size_t length = strlen(install_name);

    if (length > sizeof(suffix) - 1 &&
        strcmp(install_name + length - (sizeof(suffix) - 1), suffix) == 0)
        length -= sizeof(suffix) - 1;
    if (length + sizeof(".tbd") > size)
        return false;
    memcpy(path, install_name, length);
    memcpy(path + length, ".tbd", sizeof(".tbd"));
    return true;
}

#endif
