/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /etc/hosts as records that only this machine sees, so that an entry answers before any
 * packet is sent (ADR-1185). After a change only what differs reaches the core.
 */

#include "hosts.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "DNSCommon.h"
#include "loop.h"
#include "platform.h"
#include "uds_daemon.h"

/* ---- the form of the file ---- */

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
}

/* The next word of a line, with an end that C knows; NULL when there is none. */
static char *next_word(char **place)
{
    char *word = *place, *end;

    while (is_space(*word))
        word++;
    if (*word == 0)
        return NULL;
    for (end = word; *end != 0 && !is_space(*end);)
        end++;
    *place = *end != 0 ? end + 1 : end;
    *end = 0;
    return word;
}

static void parse_line(char *line, hosts_name each, void *context)
{
    const char *word = next_word(&line);
    mDNSAddr address = {.type = mDNSAddrType_IPv4};
    domainname first, other;
    bool has_first = false;

    if (word == NULL)
        return;
    if (inet_pton(AF_INET, word, &address.ip.v4) != 1) {
        address.type = mDNSAddrType_IPv6;
        /* An address with an interface ("%lo0") has no form in DNS and is left out. */
        if (inet_pton(AF_INET6, word, &address.ip.v6) != 1)
            return;
    }
    while ((word = next_word(&line)) != NULL) {
        if (MakeDomainNameFromDNSNameString(has_first ? &other : &first, word) == NULL)
            continue;
        if (!has_first)
            each(context, &first, &address, NULL);
        else if (!SameDomainName(&other, &first))
            each(context, &other, NULL, &first);
        has_first = true;
    }
}

void hosts_parse(const char *text, size_t size, hosts_name each, void *context)
{
    const char *const end = text + size;

    while (text < end) {
        const char *newline = memchr(text, '\n', (size_t)(end - text));
        const char *line_end = newline != NULL ? newline : end;
        const char *comment = memchr(text, '#', (size_t)(line_end - text));
        const size_t length = (size_t)((comment != NULL ? comment : line_end) - text);
        char line[HOSTS_LINE + 1];

        /* A line that is too long, or has a zero in it, is no line of this file. */
        if (length <= HOSTS_LINE && memchr(text, 0, length) == NULL) {
            memcpy(line, text, length);
            line[length] = 0;
            parse_line(line, each, context);
        }
        text = newline != NULL ? newline + 1 : end;
    }
}

/* ---- the records ---- */

struct entry {
    AuthRecord record; /* first: the core gives it back by this address */
    struct entry *next;
    mDNSu32 hash;
    bool found;
};

enum { PLACES = 16384, SETTLE = 100 };

static struct entry *entries[PLACES];
static size_t entry_count, no_room;
static const char *hosts_path;
static int hosts_fd = -1;
static struct watch *hosts_watch;
static struct timer read_again;

/* Called by the core when it has told everyone that a record is gone. */
void FreeEtcHosts(mDNS *m, AuthRecord *record, mStatus result)
{
    (void)m;
    if (result == mStatus_MemFree)
        free(record);
}

static void add(void *context, const domainname *name, const mDNSAddr *address,
                const domainname *same_as)
{
    /* The one of the core's hashes that spreads names which differ in little. */
    const mDNSu32 hash = mDNS_DomainNameFNV1aHash(name);
    struct entry **place = &entries[hash % PLACES], *one = calloc(1, sizeof(*one));
    const mDNSu16 type = address == NULL                      ? kDNSType_CNAME
                         : address->type == mDNSAddrType_IPv4 ? kDNSType_A
                                                              : kDNSType_AAAA;
    ResourceRecord *record;

    if (one == NULL)
        return;
    mDNS_SetupResourceRecord(&one->record, NULL, mDNSInterface_LocalOnly, type, 1,
                             kDNSRecordTypeKnownUnique, AuthRecordLocalOnly, FreeEtcHosts, NULL);
    AssignDomainName(&one->record.namestorage, name);
    record = &one->record.resrec;
    if (type == kDNSType_A)
        record->rdata->u.ipv4 = address->ip.v4;
    else if (type == kDNSType_AAAA)
        record->rdata->u.ipv6 = address->ip.v6;
    else
        AssignDomainName(&record->rdata->u.name, same_as);
    SetNewRData(record, NULL, 0);
    one->record.RRSet = (uintptr_t)entries; /* a name may have several addresses */
    one->hash = hash;
    one->found = true;

    for (struct entry *other = *place; other != NULL; other = other->next)
        if (other->hash == hash && other->record.resrec.rrtype == type &&
            SameDomainName(other->record.resrec.name, name) &&
            IdenticalSameNameRecord(&other->record.resrec, record)) {
            other->found = true;
            free(one);
            return;
        }
    if (entry_count == HOSTS_NAMES) {
        no_room++;
        free(one);
        return;
    }
    if (mDNS_Register(context, &one->record) != mStatus_NoError) {
        free(one);
        return;
    }
    one->next = *place;
    *place = one;
    entry_count++;
}

static void drop_unfound(mDNS *m)
{
    for (size_t i = 0; i < PLACES; i++)
        for (struct entry **place = &entries[i]; *place != NULL;) {
            struct entry *one = *place;

            if (one->found) {
                one->found = false;
                place = &one->next;
                continue;
            }
            *place = one->next;
            entry_count--;
            mDNS_Deregister(m, &one->record);
        }
}

/* ---- the file ---- */

/* False when it is there and cannot be read, and then the old names stay. */
static bool read_file(char **text, size_t *size)
{
    struct stat about;
    int fd = open(hosts_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    bool good = false;

    *text = NULL;
    *size = 0;
    if (fd < 0)
        return errno == ENOENT;
    if (fstat(fd, &about) == 0 && S_ISREG(about.st_mode) && about.st_size <= HOSTS_SIZE &&
        (*text = malloc((size_t)about.st_size + 1)) != NULL) {
        const ssize_t got = pread(fd, *text, (size_t)about.st_size, 0);

        good = got >= 0;
        *size = good ? (size_t)got : 0;
    }
    close(fd);
    return good;
}

static void take_file(void *context)
{
    mDNS *m = context;
    char *text;
    size_t size;

    if (read_file(&text, &size)) {
        no_room = 0;
        hosts_parse(text, size, add, m);
        drop_unfound(m);
        if (no_room > 0)
            LogMsg("%s has %u names more than there is room for", hosts_path, (unsigned)no_room);
    }
    else
        LogMsg("%s is there but was not read", hosts_path);
    free(text);
}

static void file_changed(int fd, void *context)
{
    (void)context;
    system_file_again(fd, hosts_path);
    timer_set(&read_again, system_running() + SETTLE); /* whoever writes it may not be done */
}

bool hosts_open(mDNS *m, const char *path)
{
    hosts_path = path;
    read_again = (struct timer){.due = take_file, .context = m};
    /* Watched before it is read, so that no change is missed in between. */
    hosts_fd = system_file(path);
    if (hosts_fd >= 0)
        hosts_watch = loop_watch(hosts_fd, SYSTEM_READ, file_changed, NULL);
    take_file(m);
    return hosts_watch != NULL;
}

void hosts_close(mDNS *m)
{
    timer_clear(&read_again);
    if (hosts_watch != NULL)
        loop_forget(hosts_watch);
    if (hosts_fd >= 0)
        close(hosts_fd);
    hosts_watch = NULL;
    hosts_fd = -1;
    drop_unfound(m); /* none of them is marked */
}
