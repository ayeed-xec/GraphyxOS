/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* TZif files: made in memory, so that no test depends on the machine, and the system's. */

#include "check.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct buffer {
    unsigned char *bytes;
    size_t length;
};

static void put(struct buffer *b, const void *bytes, size_t length)
{
    memcpy(b->bytes + b->length, bytes, length);
    b->length += length;
}

static void put_number(struct buffer *b, int64_t number, int width)
{
    for (int shift = (width - 1) * 8; shift >= 0; shift -= 8) {
        b->bytes[b->length++] = (unsigned char)((uint64_t)number >> shift);
    }
}

static void put_block(struct buffer *b, const struct made_file *file, int width)
{
    static const char zeros[16];
    int32_t offsets[256] = {file->first};
    unsigned char *index = calloc(file->nchanges + 1, 1);
    size_t types = 1;

    for (size_t i = 0; i < file->nchanges; i++) {
        size_t type = 0;

        while (type < types && offsets[type] != file->changes[i].offset) {
            type++;
        }
        if (type == types) {
            offsets[types++] = file->changes[i].offset;
        }
        index[i] = (unsigned char)type;
    }
    put(b, "TZif", 4);
    put(b, &file->version, 1);
    put(b, zeros, 15);
    put_number(b, 0, 4);
    put_number(b, 0, 4);
    put_number(b, (int64_t)file->nleaps, 4);
    put_number(b, (int64_t)file->nchanges, 4);
    put_number(b, (int64_t)types, 4);
    put_number(b, 4, 4);
    for (size_t i = 0; i < file->nchanges; i++) {
        put_number(b, file->changes[i].time, width);
    }
    put(b, index, file->nchanges);
    for (size_t i = 0; i < types; i++) {
        put_number(b, offsets[i], 4);
        put(b, zeros, 2);
    }
    put(b, "XXX", 4);
    for (size_t i = 0; i < file->nleaps; i++) {
        put_number(b, file->leaps[i].time, width);
        put_number(b, file->leaps[i].correction, 4);
    }
    free(index);
}

size_t make_file(const struct made_file *file, unsigned char **bytes)
{
    size_t size =
        4096 + file->nchanges * 9 + file->nleaps * 12 + (file->footer ? strlen(file->footer) : 0);
    struct buffer b = {malloc(size), 0};

    if (file->version == 0) {
        put_block(&b, file, 4);
    }
    else {
        const struct made_file empty = {.version = file->version};

        put_block(&b, &empty, 4);
        put_block(&b, file, 8);
        put(&b, "\n", 1);
        if (file->footer != NULL) {
            put(&b, file->footer, strlen(file->footer));
        }
        put(&b, "\n", 1);
    }
    /* To its size, so that the sanitizer sees a read behind the end. */
    *bytes = realloc(b.bytes, b.length);
    return b.length;
}

struct zone *make_zone(const struct made_file *file)
{
    static struct test_memory m;
    unsigned char *bytes;
    size_t length = make_file(file, &bytes);
    const char *why = "";
    struct zone *zone;

    test_memory_init(&m);
    zone = zone_parse(&m.mem, bytes, length, &why);
    if (zone == NULL) {
        printf("%s: %s\n", file->footer != NULL ? file->footer : "no footer", why);
    }
    CHECK(zone != NULL);
    free(bytes);
    return zone;
}

struct zone *make_footer(const char *footer)
{
    const struct made_file file = {.version = '3', .footer = footer};

    return make_zone(&file);
}

#define CHANGES(list) .changes = (list), .nchanges = sizeof(list) / sizeof((list)[0])

/* 2011-12-30 did not exist in Samoa. */
static const struct change samoa[] = {
    {1301752800, -39600}, {1316872800, -36000}, {1325239200, 50400}, {1333202400, 46800}};
/* Old local mean times: a gap of 28 seconds, and one hour that comes twice minus some. */
static const struct change mean_time[] = {{-1000000, 3600}, {-500000, 1172}, {200000, 1200}};
/* The day repeats, as in Alaska in 1867. */
static const struct change repeated_day[] = {{1000000000, -32400 - 122}};
/* Back over the gap that has just been, and forwards again. */
static const struct change restless[] = {
    {1600000000, 7200},  {1600000600, 3600},   {1600001200, 7200}, {1600001207, 0},
    {1600002000, 86399}, {1600002001, -80000}, {1600090000, 3600}, {1600090061, 0}};

const struct named_zone made_zones[] = {
    {"New York", {.version = '2', .footer = "EST5EDT,M3.2.0,M11.1.0"}, 1773558000},
    {"Berlin", {.version = '2', .footer = "CET-1CEST,M3.5.0,M10.5.0/3"}, 1792890000},
    {"Lord Howe", {.version = '2', .footer = "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0"}, 1775314800},
    {"Dublin", {.version = '2', .footer = "IST-1GMT0,M10.5.0,M3.5.0/1"}, 1774746000},
    {"Nuuk", {.version = '3', .footer = "<-02>2<-01>,M3.5.0/-1,M10.5.0/0"}, 1774746000},
    {"Jerusalem", {.version = '3', .footer = "IST-2IDT,M3.4.4/26,M10.5.0"}, 1774569600},
    {"midnight", {.version = '2', .footer = "AAA3BBB,M10.3.0/0,M2.3.0/0"}, 1792292400},
    {"new year", {.version = '3', .footer = "AAA0BBB-2:30:15,J1/-3,0/100"}, 1798761600},
    {"Samoa", {.version = '2', .first = -39600, CHANGES(samoa), .footer = "<+13>-13"}, 1325239200},
    {"mean time", {.version = 0, .first = 3572, CHANGES(mean_time)}, -500000},
    {"repeated day", {.version = '2', .first = 53878, CHANGES(repeated_day)}, 1000000000},
    {"restless", {.version = '2', .first = 3600, CHANGES(restless), .footer = "AAA0"}, 1600000000},
};
const size_t made_zone_count = sizeof(made_zones) / sizeof(made_zones[0]);

unsigned char *file_read(const char *path, size_t *length)
{
    FILE *f = fopen(path, "rb");
    unsigned char *bytes;

    if (f == NULL) {
        return NULL;
    }
    bytes = malloc(CALENDAR_ZONE_BYTES_MAX + 1);
    *length = fread(bytes, 1, CALENDAR_ZONE_BYTES_MAX + 1, f);
    (void)fclose(f);
    return bytes;
}

static size_t walk(const char *directory, int depth,
                   void (*use)(const char *name, const unsigned char *bytes, size_t length))
{
    DIR *d = opendir(directory);
    struct dirent *item;
    size_t found = 0;

    while (d != NULL && (item = readdir(d)) != NULL) {
        char path[1024];
        struct stat st;
        unsigned char *bytes;
        size_t length;

        (void)snprintf(path, sizeof(path), "%s/%s", directory, item->d_name);
        if (item->d_name[0] == '.' || stat(path, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            found += depth < 4 ? walk(path, depth + 1, use) : 0;
            continue;
        }
        bytes = S_ISREG(st.st_mode) ? file_read(path, &length) : NULL;
        if (bytes != NULL && length > 4 && memcmp(bytes, "TZif", 4) == 0) {
            use(path, bytes, length);
            found++;
        }
        free(bytes);
    }
    if (d != NULL) {
        (void)closedir(d);
    }
    return found;
}

size_t system_zones(void (*use)(const char *name, const unsigned char *bytes, size_t length))
{
    return walk("/usr/share/zoneinfo", 0, use);
}
