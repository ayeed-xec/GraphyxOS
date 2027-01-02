/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /etc/hosts: the form of the file, its names in the core, and its changes. The argument
 * is a folder for the file.
 */

#include <arpa/inet.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "DNSCommon.h"
#include "check.h"
#include "hosts.h"
#include "loop.h"
#include "machine.h"
#include "release.h"
#include "uds_daemon.h"

enum { CACHE = 50, PATIENCE = 10000 };

static CacheEntity cache[CACHE];
static char path[4096], other_path[4096];

/* ---- the form ---- */

static char text_of_names[1 << 16];
static size_t name_count;

static void tell(void *context, const domainname *name, const mDNSAddr *address,
                 const domainname *same_as)
{
    char first[MAX_ESCAPED_DOMAIN_NAME], second[MAX_ESCAPED_DOMAIN_NAME];
    const size_t size = strlen(text_of_names);

    (void)context;
    name_count++;
    ConvertDomainNameToCString(name, first);
    if (address != NULL)
        mDNS_snprintf(text_of_names + size, (mDNSu32)(sizeof(text_of_names) - size), "%s %#a|",
                      first, address);
    else {
        ConvertDomainNameToCString(same_as, second);
        mDNS_snprintf(text_of_names + size, (mDNSu32)(sizeof(text_of_names) - size), "%s = %s|",
                      first, second);
    }
}

static const char *parsed(const char *text, size_t size)
{
    char *copy = malloc(size > 0 ? size : 1); /* of just its size */

    memcpy(copy, text, size);
    text_of_names[0] = 0;
    name_count = 0;
    hosts_parse(copy, size, tell, NULL);
    free(copy);
    return text_of_names;
}

#define PARSED(text, wanted) CHECK(strcmp(parsed(text, sizeof(text) - 1), wanted) == 0)

static void form(void)
{
    char line[HOSTS_LINE + 64];

    PARSED("", "");
    PARSED("\n\n  \n\t\n", "");
    PARSED("192.0.2.1 a.example", "a.example. 192.0.2.1|");
    PARSED("192.0.2.1 a.example\n192.0.2.2 b.example\n",
           "a.example. 192.0.2.1|b.example. 192.0.2.2|");
    PARSED(" \t192.0.2.1\t \ta.example.\t\r\n", "a.example. 192.0.2.1|");
    PARSED("2001:db8::1 six\n", "six. 2001:db8::1|");
    PARSED("192.0.2.1 a b c\n", "a. 192.0.2.1|b. = a.|c. = a.|");
    PARSED("192.0.2.1 a A a. b\n", "a. 192.0.2.1|b. = a.|");
    PARSED("# all of it\n192.0.2.1 a # b c\n#192.0.2.1 d\n192.0.2.1 #e\n192.0.2.1 f#g",
           "a. 192.0.2.1|f. 192.0.2.1|");
    /* What is no address, or has an interface, is no line of ours. */
    PARSED("localhost 127.0.0.1\n192.0.2 a\n192.0.2.256 a\nfe80::1%lo0 localhost\n::1", "");
    /* A name that is none is passed over, and the next one is the first. */
    PARSED("192.0.2.1 a..b c d", "c. 192.0.2.1|d. = c.|");
    PARSED("192.0.2.1 a\0b\n192.0.2.2 c", "c. 192.0.2.2|");

    /* A line of 1,024 bytes counts, and one more does not. */
    memset(line, ' ', sizeof(line));
    memcpy(line, "192.0.2.1", 9);
    line[HOSTS_LINE - 1] = 'x';
    CHECK(strcmp(parsed(line, HOSTS_LINE), "x. 192.0.2.1|") == 0);
    line[HOSTS_LINE - 1] = ' ';
    line[HOSTS_LINE] = 'x';
    CHECK(strcmp(parsed(line, HOSTS_LINE + 1), "") == 0);
}

/* ---- the file ---- */

static void write_file(const char *to, const char *text)
{
    FILE *file = fopen(to, "w");

    if (file == NULL || fputs(text, file) < 0 || fclose(file) != 0) {
        perror(to);
        exit(1);
    }
}

struct ask {
    DNSQuestion question;
    unsigned added, removed;
    char last[64];
};

static void answered(mDNS *m, DNSQuestion *question, const ResourceRecord *record, QC_result what)
{
    struct ask *ask = question->QuestionContext;

    (void)m;
    if (record->RecordType == kDNSRecordTypePacketNegative)
        return;
    if (what == QC_rmv) {
        ask->removed++;
        return;
    }
    ask->added++;
    if (record->rrtype == kDNSType_A)
        inet_ntop(AF_INET, &record->rdata->u.ipv4, ask->last, sizeof(ask->last));
    else if (record->rrtype == kDNSType_AAAA)
        inet_ntop(AF_INET6, &record->rdata->u.ipv6, ask->last, sizeof(ask->last));
}

static void start(struct ask *ask, const char *name, mDNSu16 type)
{
    domainname domain;

    memset(ask, 0, sizeof(*ask));
    MakeDomainNameFromDNSNameString(&domain, name);
    mDNS_SetupQuestion(&ask->question, mDNSInterface_Any, &domain, type, answered, ask);
    CHECK(mDNS_StartQuery(&mDNSStorage, &ask->question) == mStatus_NoError);
}

static void stop(struct ask *ask)
{
    mDNS_StopQuery(&mDNSStorage, &ask->question);
}

static void run_until(const unsigned *number, unsigned wanted, int64_t ms)
{
    const int64_t end = system_running() + ms;

    while (*number < wanted && system_running() < end) {
        mDNS_Execute(&mDNSStorage);
        loop_turn(20);
    }
    mDNS_Execute(&mDNSStorage);
}

static size_t record_count(void)
{
    size_t count = 0;

    for (size_t slot = 0; slot < AUTH_HASH_SLOTS; slot++)
        for (const AuthGroup *group = mDNSStorage.rrauth.rrauth_hash[slot]; group != NULL;
             group = group->next)
            for (const AuthRecord *one = group->members; one != NULL; one = one->next)
                count += one->RecordCallback == FreeEtcHosts;
    return count;
}

static void wait_for_records(size_t wanted)
{
    const int64_t end = system_running() + PATIENCE;

    while (record_count() != wanted && system_running() < end) {
        mDNS_Execute(&mDNSStorage);
        loop_turn(20);
    }
    CHECK(record_count() == wanted);
}

static void changes(void)
{
    struct ask sun, star, two, six, later;
    const unsigned none = 0;

    write_file(path, "192.0.2.1 sun.example star.example\n192.0.2.2 two.example\n"
                     "192.0.2.3 two.example\n2001:db8::1 sun.example\n192.0.2.1 sun.example\n");
    CHECK(hosts_open(&mDNSStorage, path));
    CHECK(record_count() == 5); /* each once */
    start(&sun, "sun.example", kDNSType_A);
    start(&star, "STAR.example", kDNSType_A);
    start(&two, "two.example", kDNSType_A);
    start(&six, "sun.example", kDNSType_AAAA);
    start(&later, "later.example", kDNSType_A);
    run_until(&star.added, 1, PATIENCE); /* which takes a second question, for sun */
    CHECK(sun.added == 1 && strcmp(sun.last, "192.0.2.1") == 0);
    CHECK(star.added == 1 && strcmp(star.last, "192.0.2.1") == 0);
    CHECK(two.added == 2);
    CHECK(six.added == 1 && strcmp(six.last, "2001:db8::1") == 0);
    CHECK(later.added == 0);

    /* Written in place: who waits for a new name gets it, and the others hear nothing. */
    write_file(path, "192.0.2.1 sun.example star.example\n2001:db8::1 sun.example\n"
                     "192.0.2.3 two.example\n192.0.2.9 later.example\n");
    run_until(&later.added, 1, PATIENCE);
    CHECK(later.added == 1 && strcmp(later.last, "192.0.2.9") == 0);
    CHECK(two.added == 2 && two.removed == 1);
    CHECK(sun.added == 1 && sun.removed == 0 && star.added == 1 && six.added == 1);

    /* A new file with the name, as editors do it, and after that one more change. */
    write_file(other_path, "192.0.2.10 later.example\n");
    CHECK(rename(other_path, path) == 0);
    run_until(&later.added, 2, PATIENCE);
    CHECK(strcmp(later.last, "192.0.2.10") == 0 && later.removed == 1);
    CHECK(sun.removed == 1);
    wait_for_records(1);
    write_file(path, "192.0.2.11 later.example\n");
    run_until(&later.added, 3, PATIENCE);
    CHECK(strcmp(later.last, "192.0.2.11") == 0);

    /* Gone and there again. */
    CHECK(unlink(path) == 0);
    wait_for_records(0);
    write_file(path, "192.0.2.12 later.example\n");
    run_until(&later.added, 4, PATIENCE);
    CHECK(strcmp(later.last, "192.0.2.12") == 0);

    /* One that is no file leaves the names as they were. */
    CHECK(unlink(path) == 0 && mkdir(path, 0755) == 0);
    run_until(&none, 1, 400);
    CHECK(record_count() == 1);
    CHECK(rmdir(path) == 0);
    wait_for_records(0);

    stop(&sun);
    stop(&star);
    stop(&two);
    stop(&six);
    stop(&later);
    hosts_close(&mDNSStorage);
    run_until(&none, 1, 0);
}

/* As many names as there is room for, and more. */
static void many(void)
{
    enum { MORE = HOSTS_NAMES + 10 };
    FILE *file = fopen(path, "w");
    struct ask last, beyond;
    const unsigned none = 0;
    int64_t begin;

    for (int i = 0; i < MORE; i++)
        fprintf(file, "192.0.2.1 n%d.example\n", i);
    fclose(file);
    begin = system_running();
    CHECK(hosts_open(&mDNSStorage, path));
    printf("hosts: %d names in %d ms\n", HOSTS_NAMES, (int)(system_running() - begin));
    CHECK(record_count() == HOSTS_NAMES);
    start(&last, "n65535.example", kDNSType_A);
    start(&beyond, "n65536.example", kDNSType_A);
    run_until(&none, 1, 0);
    CHECK(last.added == 1 && beyond.added == 0);
    stop(&last);
    stop(&beyond);
    hosts_close(&mDNSStorage);
    run_until(&none, 1, 0);
    CHECK(record_count() == 0);
    CHECK(unlink(path) == 0);
}

int main(int count, char **words)
{
    const unsigned none = 0;

    if (count != 2)
        return 2;
    snprintf(path, sizeof(path), "%s/hosts", words[1]);
    snprintf(other_path, sizeof(other_path), "%s/hosts.new", words[1]);
    signal(SIGPIPE, SIG_IGN);
    if (!loop_open())
        return 1;
    machine_loopback();
    form();
    CHECK(mDNS_Init(&mDNSStorage, NULL, cache, CACHE, mDNS_Init_AdvertiseLocalAddresses,
                    mDNS_Init_NoInitCallback, mDNS_Init_NoInitCallbackContext) == mStatus_NoError);
    changes();
    many();
    mDNS_StartExit(&mDNSStorage);
    run_until(&none, 1, 0);
    mDNS_FinalExit(&mDNSStorage);
    release_core(&mDNSStorage);
    loop_close();
    return finish("hosts");
}
