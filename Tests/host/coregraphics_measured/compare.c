// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// compare <probe> <file of the Mac's results> <file with our lines> <file of differences>
// <processor>
//
// Every line that the Mac printed has to be among ours, byte for byte, and the other way around.
// A line that is not has to be named in the list of differences, and every difference in the list
// has to be there still, in as many lines as it says: a list that grew old fails like a wrong
// pixel does. A line of the list is
//
//     <probe> <check> <lines> <kind> <pattern>
//
// where <pattern> is a shell pattern for the rest of the Mac's line (or of ours, where the Mac has
// none), and <kind> is one of
//     bytes:N    the same but for numbers in hex=, sum= and byte= that are at most N apart
//     digits:E   the same but for numbers that are at most E apart, relative to the larger one
//     other      anything; the comment above the line has to say why
//     later      anything; it waits for a later phase
// The first line of the list that matches counts. <probe>@<processor> is for that processor alone:
// macOS itself prints some lines differently on x86_64 and on arm64.

#include <ctype.h>
#include <fnmatch.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct line {
    char *text, *key;
    int copy; // how many lines with the same key came before
    bool used;
};

struct lines {
    struct line *at;
    size_t count, room;
};

struct difference {
    char check[64], kind[32], pattern[512];
    unsigned long lines, seen;
    int number; // in the file
};

static void fail(const char *what, const char *name)
{
    fprintf(stderr, "compare: %s %s\n", what, name);
    exit(2);
}

static void *must(void *memory)
{
    if (memory == NULL)
        fail("no", "memory");
    return memory;
}

// What says which question a line answers: the check and the fields below.
static char *key_of(const char *text)
{
    static const char *const names[] = {"case",    "i",    "y",     "row",     "x",   "point",
                                        "pattern", "step", "to",    "from",    "dst", "src",
                                        "mode",    "name", "which", "element", "op"};
    char *key = must(calloc(strlen(text) + 2, 1)), *copy = must(strdup(text)), *rest = copy;

    for (char *word = strsep(&rest, " "); word != NULL; word = strsep(&rest, " ")) {
        size_t length = strcspn(word, "=");
        bool named = word == copy;

        for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
            named = named || (word[length] == '=' && strlen(names[i]) == length &&
                              memcmp(word, names[i], length) == 0);
        if (named)
            strcat(strcat(key, word), " ");
    }
    free(copy);
    return key;
}

// "<check> <field>=...". The results also hold what the system wrote when a probe ended a program
// on purpose.
static bool is_answer(const char *text)
{
    size_t check = strspn(text, "abcdefghijklmnopqrstuvwxyz0123456789-");
    size_t field = check + 1;

    if (check == 0 || text[check] != ' ')
        return false;
    field += strspn(text + field, "abcdefghijklmnopqrstuvwxyz0123456789-");
    return field > check + 1 && text[field] == '=';
}

static void add(struct lines *lines, const char *text)
{
    struct line line = {.text = must(strdup(text)), .key = key_of(text)};

    for (size_t i = 0; i < lines->count; i++)
        line.copy += strcmp(lines->at[i].key, line.key) == 0;
    if (lines->count == lines->room) {
        lines->room = lines->room * 2 + 256;
        lines->at = must(realloc(lines->at, lines->room * sizeof *lines->at));
    }
    lines->at[lines->count++] = line;
}

// The lines from `first` to the next "== exit", or all of them without `first`.
static struct lines lines_read(const char *name, const char *first)
{
    struct lines lines = {0};
    FILE *file = fopen(name, "r");
    char *text = NULL;
    size_t room = 0;
    bool inside = first == NULL;

    if (file == NULL)
        fail("cannot read", name);
    while (getline(&text, &room, file) >= 0) {
        text[strcspn(text, "\n")] = 0;
        if (first != NULL && strncmp(text, "== ", 3) == 0)
            inside = strncmp(text, first, strlen(first)) == 0;
        else if (inside && is_answer(text))
            add(&lines, text);
    }
    free(text);
    fclose(file);
    return lines;
}

static struct difference *differences_read(const char *name, const char *probe,
                                           const char *processor, size_t *count)
{
    struct difference *all = NULL;
    FILE *file = fopen(name, "r");
    char *text = NULL;
    size_t room = 0;
    int number = 0;

    if (file == NULL)
        fail("cannot read", name);
    while (getline(&text, &room, file) >= 0) {
        struct difference d = {.number = ++number};
        char of[64];

        text[strcspn(text, "\n")] = 0;
        if (text[0] == 0 || text[0] == '#')
            continue;
        if (sscanf(text, "%63s %63s %lu %31s %511[^\n]", of, d.check, &d.lines, d.kind,
                   d.pattern) != 5)
            fail("cannot understand the difference", text);
        char *only = strchr(of, '@');

        if (only != NULL)
            *only++ = 0;
        if (strcmp(of, probe) != 0 || (only != NULL && strcmp(only, processor) != 0))
            continue;
        all = must(realloc(all, (*count + 1) * sizeof *all));
        all[(*count)++] = d;
    }
    free(text);
    fclose(file);
    return all;
}

static int hex_digit(char c)
{
    return isdigit((unsigned char)c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// bytes:N. Both lines are the same but for the values of the fields that hold bytes.
static bool bytes_near(const char *a, const char *b, double limit)
{
    while (*a != 0 && *b != 0) {
        size_t length = strcspn(a, " "), other = strcspn(b, " ");
        size_t name = strcspn(a, "=") + 1;

        if (length != other || memcmp(a, b, length) != 0) {
            if (name > length || strncmp(a, b, name) != 0)
                return false;
            if (strncmp(a, "byte=", 5) == 0 || strncmp(a, "sum=", 4) == 0) {
                if (fabs(strtod(a + name, NULL) - strtod(b + name, NULL)) > limit)
                    return false;
            }
            else if (strncmp(a, "hex=", 4) != 0 && strncmp(a, "rgba=", 5) != 0 &&
                     strncmp(a, "out=", 4) != 0)
                return false;
            else if (length != other)
                return false;
            else
                for (size_t i = name; i + 1 < length; i += 2) {
                    int high = hex_digit(a[i]), low = hex_digit(a[i + 1]);
                    int high2 = hex_digit(b[i]), low2 = hex_digit(b[i + 1]);

                    if (high < 0 || low < 0 || high2 < 0 || low2 < 0 ||
                        abs(high * 16 + low - high2 * 16 - low2) > limit)
                        return false;
                }
        }
        a += length + (a[length] == ' ');
        b += other + (b[other] == ' ');
    }
    return *a == *b;
}

// digits:E. Both lines are the same but for the numbers, which are compared as numbers.
static bool digits_near(const char *a, const char *b, double limit)
{
    while (*a != 0 && *b != 0) {
        char *end, *other;
        double x = strtod(a, &end), y = strtod(b, &other);

        if (end != a && other != b) {
            // Numbers near 0 come from sums of numbers near 1.
            double size = fmax(1, fmax(fabs(x), fabs(y)));

            if (!(fabs(x - y) <= limit * size) && !(isnan(x) && isnan(y)) && !(x == y))
                return false;
            a = end;
            b = other;
        }
        else if (*a++ != *b++)
            return false;
    }
    return *a == *b;
}

static bool is_allowed(struct difference *all, size_t count, const char *mac, const char *ours)
{
    const char *text = mac != NULL ? mac : ours;
    size_t check = strcspn(text, " ");

    for (size_t i = 0; i < count; i++) {
        struct difference *d = &all[i];
        const char *limit = strchr(d->kind, ':');

        if (strlen(d->check) != check || memcmp(d->check, text, check) != 0 ||
            fnmatch(d->pattern, text[check] != 0 ? text + check + 1 : "", 0) != 0)
            continue;
        d->seen++;
        if (strcmp(d->kind, "later") == 0 || strcmp(d->kind, "other") == 0)
            return true;
        if (mac == NULL || ours == NULL || limit == NULL)
            return false;
        if (strncmp(d->kind, "bytes:", 6) == 0)
            return bytes_near(mac, ours, strtod(limit + 1, NULL));
        return strncmp(d->kind, "digits:", 7) == 0 &&
               digits_near(mac, ours, strtod(limit + 1, NULL));
    }
    return false;
}

int main(int count, char **arguments)
{
    char first[256];
    unsigned long same = 0, known = 0, later = 0, wrong = 0;
    size_t differences = 0;

    if (count != 6)
        fail("usage: compare <probe> <results> <ours> <differences>", "<processor>");
    snprintf(first, sizeof first, "== probe coregraphics/%s arch=%s ", arguments[1], arguments[5]);

    struct lines mac = lines_read(arguments[2], first), ours = lines_read(arguments[3], NULL);
    struct difference *all =
        differences_read(arguments[4], arguments[1], arguments[5], &differences);

    if (mac.count == 0)
        fail("the results have no lines of", arguments[1]);
    for (size_t i = 0; i < mac.count; i++) {
        struct line *match = NULL;

        for (size_t j = 0; j < ours.count && match == NULL; j++)
            if (!ours.at[j].used && ours.at[j].copy == mac.at[i].copy &&
                strcmp(ours.at[j].key, mac.at[i].key) == 0)
                match = &ours.at[j];
        if (match != NULL)
            match->used = true;
        if (match != NULL && strcmp(match->text, mac.at[i].text) == 0)
            same++;
        else if (!is_allowed(all, differences, mac.at[i].text, match ? match->text : NULL)) {
            wrong++;
            printf("mac:  %s\nours: %s\n", mac.at[i].text, match ? match->text : "(no line)");
        }
    }
    for (size_t j = 0; j < ours.count; j++)
        if (!ours.at[j].used && !is_allowed(all, differences, NULL, ours.at[j].text)) {
            wrong++;
            printf("mac:  (no line)\nours: %s\n", ours.at[j].text);
        }
    for (size_t i = 0; i < differences; i++) {
        *(strcmp(all[i].kind, "later") == 0 ? &later : &known) += all[i].seen;
        if (all[i].seen != all[i].lines) {
            wrong++;
            printf("line %d of the list says %lu lines and there are %lu: %s %s\n", all[i].number,
                   all[i].lines, all[i].seen, all[i].check, all[i].pattern);
        }
    }
    printf("%s: %lu lines as on the Mac, %lu known differences, %lu for later phases, %lu wrong\n",
           arguments[1], same, known, later, wrong);
    return wrong != 0;
}
