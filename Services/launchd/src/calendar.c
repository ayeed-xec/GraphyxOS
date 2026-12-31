/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Two clocks appear here: UTC, and local seconds, which are UTC plus the offset of the
 * zone and count the days of the wall calendar from 1970 as if they were UTC.
 *
 * The rules for hours that are missing or come twice are one rule. The highest local time
 * the zone has shown so far is a mark. An entry with Hour is due when the mark passes a
 * minute that matches: a gap passes all of its minutes at its end, and a repeated hour does
 * not move the mark. An entry without Hour looks at the local time alone.
 */

#include "calendar.h"

#include <errno.h>
#include <string.h>

#define HOUR_SECONDS 3600
#define DAY_SECONDS 86400
#define DAY_MINUTES 1440

/* The calendar repeats after 400 years, with its weekdays. */
#define CYCLE_SECONDS (INT64_C(146097) * DAY_SECONDS)

/* The offsets that RFC 9636 allows. A time that comes twice does so within their distance. */
#define OFFSET_MIN (-89999)
#define OFFSET_MAX 93599
#define OFFSET_RANGE (OFFSET_MAX - OFFSET_MIN)

/* 29 February can be eight years away (2096 to 2104). */
#define SEARCH_YEARS 9
#define SEARCH_SECONDS (INT64_C(366) * SEARCH_YEARS * DAY_SECONDS)

/* ---- days ---- */

static int64_t floor_div(int64_t a, int64_t b)
{
    return a / b - (a % b < 0);
}

static int64_t floor_mod(int64_t a, int64_t b)
{
    int64_t rest = a % b;

    return rest < 0 ? rest + b : rest;
}

static bool leap_year(int64_t year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static int month_length(int64_t year, int month)
{
    static const int8_t lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    return lengths[month - 1] + (month == 2 && leap_year(year));
}

/* A year that starts in March has its leap day at the end, so no month needs a table. */
static int64_t day_number(int64_t year, int month, int day)
{
    int64_t y = year - (month <= 2);
    int64_t in_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;

    return y * 365 + floor_div(y, 4) - floor_div(y, 100) + floor_div(y, 400) + in_year - 719468;
}

static void day_date(int64_t number, int64_t *year, int *month, int *day)
{
    int64_t shifted = number + 719468;
    int64_t in_cycle = floor_mod(shifted, 146097);
    int64_t y = (in_cycle - in_cycle / 1460 + in_cycle / 36524 - in_cycle / 146096) / 365;
    int64_t in_year = in_cycle - (365 * y + y / 4 - y / 100);
    int64_t m = (5 * in_year + 2) / 153;

    *day = (int)(in_year - (153 * m + 2) / 5) + 1;
    *month = (int)(m < 10 ? m + 3 : m - 9);
    *year = y + floor_div(shifted, 146097) * 400 + (*month <= 2);
}

/* 1 January 1970 was a Thursday. */
static int day_weekday(int64_t number)
{
    return (int)floor_mod(number + 4, 7);
}

/* ---- the property list ---- */

static const struct {
    const char *key;
    int8_t min;
    int8_t max;
    size_t at;
} fields[] = {
    {"Minute", 0, 59, offsetof(struct calendar_entry, minute)},
    {"Hour", 0, 23, offsetof(struct calendar_entry, hour)},
    {"Day", 1, 31, offsetof(struct calendar_entry, day)},
    {"Weekday", 0, 7, offsetof(struct calendar_entry, weekday)},
    {"Month", 1, 12, offsetof(struct calendar_entry, month)},
};

#define FIELD_COUNT (sizeof(fields) / sizeof(fields[0]))

static bool known_field(const char *key)
{
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        if (strcmp(key, fields[i].key) == 0) {
            return true;
        }
    }
    return false;
}

static bool entry_parse(struct log *log, const char *label, const struct plist *value,
                        struct calendar_entry *entry)
{
    if (value->type != PLIST_DICT) {
        log_message(log, LOG_NOTE, "%s: StartCalendarInterval: entry is not a dictionary; ignored",
                    label);
        return false;
    }
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        const struct plist *item = plist_dict_get(value, fields[i].key);
        int8_t number = -1;

        if (item != NULL) {
            /* Without the key alone, the job would start more often than its author wrote. */
            if (item->type != PLIST_INTEGER) {
                log_message(log, LOG_NOTE,
                            "%s: StartCalendarInterval: %s is not an integer; entry ignored", label,
                            fields[i].key);
                return false;
            }
            if (item->u.integer < fields[i].min || item->u.integer > fields[i].max) {
                log_message(log, LOG_NOTE,
                            "%s: StartCalendarInterval: %s %lld is out of range; entry ignored",
                            label, fields[i].key, (long long)item->u.integer);
                return false;
            }
            number = (int8_t)item->u.integer;
        }
        *(int8_t *)((char *)entry + fields[i].at) = number;
    }
    for (size_t i = 0; i < value->u.dict.count; i++) {
        if (!known_field(value->u.dict.keys[i])) {
            log_message(log, LOG_NOTE, "%s: StartCalendarInterval: unknown key %s; key ignored",
                        label, value->u.dict.keys[i]);
        }
    }
    if (entry->weekday == 7) {
        entry->weekday = 0;
    }
    /* 2000 has a 29 February. A weekday comes in every month. */
    if (entry->weekday < 0 && entry->month > 0 && entry->day > month_length(2000, entry->month)) {
        log_message(log, LOG_NOTE,
                    "%s: StartCalendarInterval: month %d has no day %d; entry is never due", label,
                    entry->month, entry->day);
        return false;
    }
    return true;
}

int calendar_parse(const struct alloc *mem, struct log *log, const char *label,
                   const struct plist *value, struct calendar_entry **entries, size_t *count)
{
    struct calendar_entry found[CALENDAR_ENTRIES_MAX];
    const struct plist *const *items = &value;
    size_t nitems = 1;
    size_t n = 0;

    *entries = NULL;
    *count = 0;
    if (value->type == PLIST_ARRAY) {
        items = (const struct plist *const *)value->u.array.items;
        nitems = value->u.array.count;
    }
    else if (value->type != PLIST_DICT) {
        log_message(log, LOG_NOTE,
                    "%s: StartCalendarInterval: key is not a dictionary or an array; ignored",
                    label);
        return 0;
    }
    for (size_t i = 0; i < nitems; i++) {
        if (n == CALENDAR_ENTRIES_MAX) {
            log_message(log, LOG_NOTE,
                        "%s: StartCalendarInterval: more than %u entries; the rest is ignored",
                        label, CALENDAR_ENTRIES_MAX);
            break;
        }
        n += entry_parse(log, label, items[i], &found[n]);
    }
    if (n == 0) {
        return 0;
    }
    *entries = mem->alloc(mem->ctx, n * sizeof(**entries));
    if (*entries == NULL) {
        return ENOMEM;
    }
    memcpy(*entries, found, n * sizeof(**entries));
    *count = n;
    return 0;
}

/* ---- the rule for the time after the last change of a file ---- */

enum rule_kind {
    RULE_JULIAN,  /* Jn: 1 to 365, and 29 February is never counted */
    RULE_ORDINAL, /* n: 0 to 365, and it is */
    RULE_WEEKDAY, /* Mm.w.d: weekday d of week w, of which 5 is the last */
};

struct rule {
    enum rule_kind kind;
    int day;
    int week;
    int month;
    int32_t time; /* seconds after midnight; -167 to 167 hours */
};

struct footer {
    int32_t standard;
    int32_t daylight;
    bool changes; /* has daylight and the rules */
    struct rule start;
    struct rule end;
};

struct text {
    const unsigned char *at;
    const unsigned char *end;
};

static bool take(struct text *t, char c)
{
    if (t->at == t->end || *t->at != (unsigned char)c) {
        return false;
    }
    t->at++;
    return true;
}

static bool take_number(struct text *t, int digits, int min, int max, int *number)
{
    int n = 0;
    int taken = 0;

    while (taken < digits && t->at < t->end && *t->at >= '0' && *t->at <= '9') {
        n = n * 10 + (*t->at++ - '0');
        taken++;
    }
    *number = n;
    return taken > 0 && n >= min && n <= max;
}

/* [+-]hh[:mm[:ss]] */
static bool take_time(struct text *t, int digits, int max_hours, int32_t *seconds)
{
    bool negative = take(t, '-');
    int hours;
    int minutes = 0;
    int rest = 0;

    if (!negative) {
        (void)take(t, '+');
    }
    if (!take_number(t, digits, 0, max_hours, &hours)) {
        return false;
    }
    if (take(t, ':')) {
        if (!take_number(t, 2, 0, 59, &minutes) ||
            (take(t, ':') && !take_number(t, 2, 0, 59, &rest))) {
            return false;
        }
    }
    *seconds = hours * HOUR_SECONDS + minutes * 60 + rest;
    if (negative) {
        *seconds = -*seconds;
    }
    return true;
}

/* Three letters or more; between < and > also digits and signs. */
static bool take_name(struct text *t)
{
    bool quoted = take(t, '<');
    size_t length = 0;

    for (; t->at < t->end; t->at++, length++) {
        unsigned char c = *t->at;
        bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        bool other = (c >= '0' && c <= '9') || c == '+' || c == '-';

        if (!letter && !(quoted && other)) {
            break;
        }
    }
    return length >= 3 && (!quoted || take(t, '>'));
}

static bool take_rule(struct text *t, struct rule *rule)
{
    memset(rule, 0, sizeof(*rule));
    rule->time = 2 * HOUR_SECONDS;
    if (!take(t, ',')) {
        return false;
    }
    if (take(t, 'M')) {
        rule->kind = RULE_WEEKDAY;
        if (!take_number(t, 2, 1, 12, &rule->month) || !take(t, '.') ||
            !take_number(t, 1, 1, 5, &rule->week) || !take(t, '.') ||
            !take_number(t, 1, 0, 6, &rule->day)) {
            return false;
        }
    }
    else if (take(t, 'J')) {
        rule->kind = RULE_JULIAN;
        if (!take_number(t, 3, 1, 365, &rule->day)) {
            return false;
        }
    }
    else {
        rule->kind = RULE_ORDINAL;
        if (!take_number(t, 3, 0, 365, &rule->day)) {
            return false;
        }
    }
    return !take(t, '/') || take_time(t, 3, 167, &rule->time);
}

static bool footer_parse(struct text t, struct footer *footer)
{
    int32_t west;

    memset(footer, 0, sizeof(*footer));
    /* POSIX counts to the west. */
    if (!take_name(&t) || !take_time(&t, 2, 24, &west)) {
        return false;
    }
    footer->standard = -west;
    if (t.at == t.end) {
        return true;
    }
    footer->changes = true;
    if (!take_name(&t)) {
        return false;
    }
    footer->daylight = footer->standard + HOUR_SECONDS;
    if (t.at < t.end && *t.at != ',') {
        if (!take_time(&t, 2, 24, &west)) {
            return false;
        }
        footer->daylight = -west;
    }
    return take_rule(&t, &footer->start) && take_rule(&t, &footer->end) && t.at == t.end;
}

/* When the rule comes in that year, for a clock with this offset. */
static int64_t rule_moment(const struct rule *rule, int64_t year, int32_t offset)
{
    int64_t day;

    if (rule->kind == RULE_WEEKDAY) {
        day = day_number(year, rule->month, 1);
        day += floor_mod(rule->day - day_weekday(day), 7) + 7 * (rule->week - 1);
        if (day - day_number(year, rule->month, 1) >= month_length(year, rule->month)) {
            day -= 7;
        }
    }
    else {
        day = day_number(year, 1, 1) + rule->day;
        if (rule->kind == RULE_JULIAN && !(leap_year(year) && rule->day >= 60)) {
            day--;
        }
    }
    return day * DAY_SECONDS + rule->time - offset;
}

static int64_t footer_start(const struct footer *footer, int64_t year)
{
    return rule_moment(&footer->start, year, footer->standard);
}

static int64_t footer_end(const struct footer *footer, int64_t year)
{
    return rule_moment(&footer->end, year, footer->daylight);
}

/* The year of a moment in the first cycle. */
static int64_t moment_year(int64_t utc)
{
    int64_t year;
    int month;
    int day;

    day_date(utc / DAY_SECONDS, &year, &month, &day);
    return year;
}

static int32_t footer_offset(const struct footer *footer, int64_t utc)
{
    int64_t moment = floor_mod(utc, CYCLE_SECONDS);
    int64_t year;

    if (!footer->changes) {
        return footer->standard;
    }
    /* The hours of a rule can move it a week, into another year than its own. */
    year = moment_year(moment);
    for (int64_t y = year - 2; y <= year + 1; y++) {
        int64_t start = footer_start(footer, y);
        int64_t end;

        if (moment < start) {
            break;
        }
        end = footer_end(footer, y);
        if (end < start) {
            end = footer_end(footer, y + 1);
        }
        if (moment < end) {
            return footer->daylight;
        }
    }
    return footer->standard;
}

/* The next moment after utc at which one of the rules comes. */
static int64_t footer_change(const struct footer *footer, int64_t utc)
{
    int64_t moment = floor_mod(utc, CYCLE_SECONDS);
    int64_t next = INT64_MAX;
    int64_t year;

    if (!footer->changes) {
        return INT64_MAX;
    }
    year = moment_year(moment);
    for (int64_t y = year - 1; y <= year + 2; y++) {
        int64_t start = footer_start(footer, y);
        int64_t end = footer_end(footer, y);

        if (start > moment && start < next) {
            next = start;
        }
        if (end > moment && end < next) {
            next = end;
        }
    }
    return utc + (next - moment);
}

/* ---- TZif (RFC 9636) ---- */

struct zone {
    bool has_footer; /* it holds from the last change on, or always without one */
    struct footer footer;
    int32_t first; /* before the first change */
    size_t count;
    int32_t *offsets; /* from times[i] on; behind the times */
    int64_t times[];
};

#define HEADER_BYTES 44u
#define TYPE_BYTES 6u

struct block {
    uint32_t isut;
    uint32_t isstd;
    uint32_t leaps;
    uint32_t times;
    uint32_t types;
    uint32_t chars;
    size_t width; /* bytes of a time */
    const unsigned char *data;
    uint64_t length;
};

static uint32_t read_32(const unsigned char *at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static int64_t read_time(const unsigned char *at, size_t width)
{
    if (width == 4) {
        return (int32_t)read_32(at);
    }
    return (int64_t)((uint64_t)read_32(at) << 32 | read_32(at + 4));
}

/* Leaves t behind the block. The counts are 32 bits, so no sum of them overflows 64. */
static const char *block_read(struct text *t, size_t width, struct block *block)
{
    const unsigned char *header = t->at;
    size_t left = (size_t)(t->end - t->at);

    if (left < HEADER_BYTES) {
        return "the file is cut off";
    }
    if (memcmp(header, "TZif", 4) != 0) {
        return "not a TZif file";
    }
    *block = (struct block){
        .isut = read_32(header + 20),
        .isstd = read_32(header + 24),
        .leaps = read_32(header + 28),
        .times = read_32(header + 32),
        .types = read_32(header + 36),
        .chars = read_32(header + 40),
        .width = width,
        .data = header + HEADER_BYTES,
    };
    block->length = (uint64_t)block->times * (width + 1) + (uint64_t)block->types * TYPE_BYTES +
                    block->chars + (uint64_t)block->leaps * (width + 4) + block->isstd +
                    block->isut;
    if (block->length > left - HEADER_BYTES) {
        return "the file is cut off";
    }
    t->at += HEADER_BYTES + (size_t)block->length;
    return NULL;
}

static const char *types_check(const struct block *block)
{
    const unsigned char *type = block->data + (size_t)block->times * (block->width + 1);

    if (block->types == 0 || block->chars == 0 ||
        (block->isut != 0 && block->isut != block->types) ||
        (block->isstd != 0 && block->isstd != block->types)) {
        return "bad counts";
    }
    for (uint32_t i = 0; i < block->types; i++, type += TYPE_BYTES) {
        int32_t offset = (int32_t)read_32(type);

        if (offset < OFFSET_MIN || offset > OFFSET_MAX || type[4] > 1 || type[5] >= block->chars) {
            return "bad local time type";
        }
    }
    return NULL;
}

/*
 * The times of a file with leap seconds count them, and no clock of ours does: this takes
 * them out.
 */
static const char *changes_read(const struct block *block, struct zone *zone)
{
    const unsigned char *time = block->data;
    const unsigned char *index = time + (size_t)block->times * block->width;
    const unsigned char *types = index + block->times;
    const unsigned char *leap = types + (size_t)block->types * TYPE_BYTES + block->chars;
    const unsigned char *leaps_end = leap + (size_t)block->leaps * (block->width + 4);
    int64_t last_leap = -1;
    int32_t correction = 0;

    zone->first = (int32_t)read_32(types);
    for (uint32_t i = 0; i < block->times; i++, time += block->width) {
        int64_t moment = read_time(time, block->width);

        while (leap < leaps_end && read_time(leap, block->width) <= moment) {
            int64_t at = read_time(leap, block->width);

            if (at <= last_leap) {
                return "leap seconds are out of order";
            }
            last_leap = at;
            correction = (int32_t)read_32(leap + block->width);
            leap += block->width + 4;
        }
        if (__builtin_sub_overflow(moment, (int64_t)correction, &moment) ||
            (i > 0 && moment <= zone->times[i - 1])) {
            return "changes are out of order";
        }
        if (index[i] >= block->types) {
            return "a change to an unknown type";
        }
        zone->times[i] = moment;
        zone->offsets[i] = (int32_t)read_32(types + (size_t)index[i] * TYPE_BYTES);
    }
    return NULL;
}

/* A line of its own, which may be empty. */
static const char *footer_read(struct text t, struct footer *footer, bool *has_footer)
{
    const unsigned char *end;

    if (!take(&t, '\n') || t.at == t.end) {
        return "the file is cut off";
    }
    end = memchr(t.at, '\n', (size_t)(t.end - t.at));
    if (end == NULL) {
        return "the file is cut off";
    }
    *has_footer = end != t.at;
    if (*has_footer && !footer_parse((struct text){t.at, end}, footer)) {
        return "bad rule in the footer";
    }
    return NULL;
}

struct zone *zone_parse(const struct alloc *mem, const unsigned char *bytes, size_t length,
                        const char **why)
{
    struct text t = {bytes, bytes + length};
    struct footer footer = {0};
    bool has_footer = false;
    struct block block;
    struct zone *zone = NULL;
    const char *error;

    if (length > CALENDAR_ZONE_BYTES_MAX) {
        error = "the file is too big";
        goto fail;
    }
    error = block_read(&t, 4, &block);
    if (error == NULL && bytes[4] != 0) {
        /* The first block is for readers of version 1; it can be empty. */
        error = bytes[4] < '2' || bytes[4] > '4' ? "unknown version" : block_read(&t, 8, &block);
        if (error == NULL) {
            error = footer_read(t, &footer, &has_footer);
        }
    }
    if (error == NULL) {
        error = types_check(&block);
    }
    if (error != NULL) {
        goto fail;
    }

    /* The file holds that many times, so this is little more than its length. */
    zone = mem->alloc(mem->ctx, sizeof(*zone) + block.times * (sizeof(int64_t) + sizeof(int32_t)));
    if (zone == NULL) {
        error = plist_no_memory;
        goto fail;
    }
    zone->has_footer = has_footer;
    zone->footer = footer;
    zone->count = block.times;
    zone->offsets = (int32_t *)&zone->times[block.times];
    error = changes_read(&block, zone);
    if (error == NULL) {
        return zone;
    }
fail:
    zone_free(mem, zone);
    if (why != NULL) {
        *why = error;
    }
    return NULL;
}

void zone_free(const struct alloc *mem, struct zone *zone)
{
    if (zone != NULL) {
        mem->free(mem->ctx, zone);
    }
}

/* How many changes have come at this moment. */
static size_t changes_until(const struct zone *zone, int64_t utc)
{
    size_t low = 0;
    size_t high = zone->count;

    while (low < high) {
        size_t middle = low + (high - low) / 2;

        if (zone->times[middle] <= utc) {
            low = middle + 1;
        }
        else {
            high = middle;
        }
    }
    return low;
}

int32_t zone_offset(const struct zone *zone, int64_t utc)
{
    size_t done;

    if (zone == NULL) {
        return 0;
    }
    done = changes_until(zone, utc);
    if (done == zone->count && zone->has_footer) {
        return footer_offset(&zone->footer, utc);
    }
    return done == 0 ? zone->first : zone->offsets[done - 1];
}

/* The offset stays the same until then, and maybe longer. */
static int64_t zone_change(const struct zone *zone, int64_t utc)
{
    size_t done;

    if (zone == NULL) {
        return INT64_MAX;
    }
    done = changes_until(zone, utc);
    if (done < zone->count) {
        return zone->times[done];
    }
    return zone->has_footer ? footer_change(&zone->footer, utc) : INT64_MAX;
}

/* ---- the next match on the wall calendar ---- */

/* The first day from this one on that matches; INT64_MAX when none does for years. */
static int64_t entry_day(const struct calendar_entry *entry, int64_t from)
{
    int64_t year;
    int64_t last_year;
    int month;
    int day;

    day_date(from, &year, &month, &day);
    last_year = year + SEARCH_YEARS;
    while (year <= last_year) {
        if (entry->month < 0 || entry->month == month) {
            int length = month_length(year, month);
            int best = length + 1;

            if (entry->day < 0 && entry->weekday < 0) {
                best = day;
            }
            if (entry->day >= day && entry->day < best) {
                best = entry->day;
            }
            if (entry->weekday >= 0) {
                int first = day_weekday(day_number(year, month, day));
                int on = day + (entry->weekday - first + 7) % 7;

                best = on < best ? on : best;
            }
            if (best <= length) {
                return day_number(year, month, best);
            }
            month++;
        }
        else {
            year += month > entry->month;
            month = entry->month;
        }
        if (month > 12) {
            month = 1;
            year++;
        }
        day = 1;
    }
    return INT64_MAX;
}

/* The first matching minute from this one on, for an entry with Hour; both count from 1970. */
static int64_t entry_minute(const struct calendar_entry *entry, int64_t from)
{
    int64_t today = floor_div(from, DAY_MINUTES);
    int now = (int)floor_mod(from, DAY_MINUTES);
    int first = entry->hour * 60 + (entry->minute >= 0 ? entry->minute : 0);
    int last = entry->hour * 60 + (entry->minute >= 0 ? entry->minute : 59);
    int64_t day = entry_day(entry, now <= last ? today : today + 1);

    if (day == INT64_MAX) {
        return INT64_MAX;
    }
    return day * DAY_MINUTES + (day == today && now > first ? now : first);
}

/*
 * The entries without Hour. A day has a mask of the minutes that match in each of its hours.
 * Local time can go back, by less than three days, so what was found is kept for a few days:
 * a zone with thousands of changes does not make each of them look at all entries again.
 */
#define DAYS_KEPT 16
#define DAYS_NEAR 4

struct hourless {
    const struct calendar_entry *entries;
    size_t count;
    bool any;
    int64_t days[DAYS_KEPT];
    uint64_t masks[DAYS_KEPT];
    int64_t far_from; /* no day from here to before far_day matches */
    int64_t far_day;
    uint64_t far_mask; /* apart, as its slot can be the one of a day that is near */
};

static uint64_t day_mask(const struct hourless *h, int64_t day)
{
    int weekday = day_weekday(day);
    uint64_t mask = 0;
    int64_t year;
    int month;
    int in_month;

    day_date(day, &year, &month, &in_month);
    for (size_t i = 0; i < h->count; i++) {
        const struct calendar_entry *e = &h->entries[i];

        if (e->hour < 0 && (e->month < 0 || e->month == month) &&
            ((e->day < 0 && e->weekday < 0) || e->day == in_month || e->weekday == weekday)) {
            mask |= e->minute < 0 ? (UINT64_C(1) << 60) - 1 : UINT64_C(1) << e->minute;
        }
    }
    return mask;
}

static uint64_t near_mask(struct hourless *h, int64_t day)
{
    size_t slot = (size_t)floor_mod(day, DAYS_KEPT);

    if (h->days[slot] != day) {
        h->days[slot] = day;
        h->masks[slot] = day_mask(h, day);
    }
    return h->masks[slot];
}

/* The first day from this one on that matches, and its mask; INT64_MAX when there is none. */
static int64_t hourless_day(struct hourless *h, int64_t from, uint64_t *mask)
{
    int64_t far = from + DAYS_NEAR;

    for (int64_t day = from; day < far; day++) {
        *mask = near_mask(h, day);
        if (*mask != 0) {
            return day;
        }
    }
    if (far < h->far_from || far > h->far_day) {
        h->far_from = from;
        h->far_day = INT64_MAX;
        for (size_t i = 0; i < h->count; i++) {
            if (h->entries[i].hour < 0) {
                int64_t day = entry_day(&h->entries[i], far);

                h->far_day = day < h->far_day ? day : h->far_day;
            }
        }
        h->far_mask = h->far_day != INT64_MAX ? day_mask(h, h->far_day) : 0;
    }
    *mask = h->far_mask;
    return h->far_day;
}

static int64_t hourless_minute(struct hourless *h, int64_t from)
{
    int64_t day = floor_div(from, DAY_MINUTES);
    int64_t hour = floor_div(from, 60);
    uint64_t mask = near_mask(h, day);
    uint64_t rest = mask >> floor_mod(from, 60);

    if (rest != 0) {
        return from + __builtin_ctzll(rest);
    }
    if (mask != 0 && floor_mod(hour, 24) < 23) {
        return (hour + 1) * 60 + __builtin_ctzll(mask);
    }
    day = hourless_day(h, day + 1, &mask);
    return day == INT64_MAX ? INT64_MAX : day * DAY_MINUTES + __builtin_ctzll(mask);
}

/* ---- the next moment ---- */

/* Local seconds to the first whole minute that is not before them. */
static int64_t minute_from(int64_t local)
{
    return -floor_div(-local, 60);
}

static int64_t minute_seconds(int64_t minute)
{
    return minute == INT64_MAX ? INT64_MAX : minute * 60;
}

/* The highest local time up to this moment. */
static int64_t local_mark(const struct zone *zone, int64_t utc)
{
    int64_t at = utc - OFFSET_RANGE;
    int64_t mark = INT64_MIN;

    for (;;) {
        int64_t change = zone_change(zone, at);
        int64_t local = (change <= utc ? change - 1 : utc) + zone_offset(zone, at);

        mark = local > mark ? local : mark;
        if (change > utc) {
            return mark;
        }
        at = change;
    }
}

/*
 * Goes from one change of the zone to the next, for nine years: 18 changes of a real zone, and
 * fewer than 7300 of a bad file. All entries are looked at once for those with Hour, and for
 * those without it once for each day near a change, and again when a change jumps over the day
 * they were waiting for. For 512 entries that is less than 0.1 ms with a real zone, and about
 * 10 ms with the worst file that we could make (Tests/host/launchd_calendar/cost.c).
 */
bool calendar_next(const struct calendar_entry *entries, size_t count, const struct zone *zone,
                   int64_t after, int64_t *next)
{
    struct hourless hourless = {.entries = entries, .count = count, .far_from = INT64_MAX};
    int64_t hourly = INT64_MAX;
    int64_t from;
    int64_t limit;
    int64_t at;

    /* No clock shows this, and the sums below would overflow at the ends. */
    if (count == 0 || after < INT64_MIN / 2 || after > INT64_MAX / 2) {
        return false;
    }
    limit = after + SEARCH_SECONDS;
    for (size_t i = 0; i < DAYS_KEPT; i++) {
        hourless.days[i] = INT64_MIN;
    }
    from = minute_from(local_mark(zone, after) + 1);
    for (size_t i = 0; i < count; i++) {
        if (entries[i].hour < 0) {
            hourless.any = true;
        }
        else {
            int64_t minute = entry_minute(&entries[i], from);

            hourly = minute < hourly ? minute : hourly;
        }
    }
    hourly = minute_seconds(hourly);

    at = after + 1;
    while (at <= limit) {
        int64_t change = zone_change(zone, at);
        int64_t offset = zone_offset(zone, at);
        int64_t first = at + offset;
        int64_t last = (change <= limit ? change - 1 : limit) + offset;
        int64_t due = hourly;

        if (hourless.any) {
            int64_t minute = minute_seconds(hourless_minute(&hourless, minute_from(first)));

            due = minute < due ? minute : due;
        }
        if (due <= last) {
            /* Before first: it was in the gap that ends here. */
            *next = (due > first ? due : first) - offset;
            return true;
        }
        at = change;
    }
    return false;
}
