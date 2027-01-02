/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * mDNSResponder's core against RFC 1035, 2308, 2181, 5452 and 6762, with a network of
 * messages written by hand: what it asks and of whom, which answers it takes and which it
 * does not, how long it keeps them, and what it does when the network is silent, wrong or
 * damaged. Everything runs with the clock at its start and just before it wraps.
 *
 * core_check seeds <folder> writes what fuzz_packet.c starts from instead.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "DNSCommon.h"
#include "check.h"
#include "dns.h"
#include "world.h"

/* A question and what came of it. */
struct ask {
    DNSQuestion question;
    bool active;
    unsigned added, removed, negative;
    uint8_t last[4];
    mDNSu16 type;
    uint32_t ttl;
};

static void answered(mDNS *m, DNSQuestion *question, const ResourceRecord *record, QC_result what)
{
    struct ask *ask = question->QuestionContext;

    (void)m;
    ask->type = record->rrtype;
    ask->ttl = record->rroriginalttl;
    if (what == QC_rmv)
        ask->removed++;
    else if (record->RecordType == kDNSRecordTypePacketNegative)
        ask->negative++;
    else {
        ask->added++;
        if (record->rrtype == A)
            memcpy(ask->last, record->rdata->u.ipv4.b, 4);
    }
}

static void start(struct ask *ask, const char *name, uint16_t type)
{
    domainname domain;

    memset(ask, 0, sizeof(*ask));
    if (MakeDomainNameFromDNSNameString(&domain, name) == NULL)
        abort();
    mDNS_SetupQuestion(&ask->question, mDNSInterface_Any, &domain, type, answered, ask);
    ask->question.ReturnIntermed = mDNStrue;
    CHECK(mDNS_StartQuery(&mDNSStorage, &ask->question) == mStatus_NoError);
    ask->active = true;
    world_run(0);
}

static void stop(struct ask *ask)
{
    if (ask->active)
        mDNS_StopQuery(&mDNSStorage, &ask->question);
    ask->active = false;
}

/* The next message that asks for this name of a DNS server, others are passed over. */
static struct sent *asked(const char *name, uint16_t type)
{
    struct sent *sent;

    while ((sent = world_sent()) != NULL) {
        char found[256];
        uint16_t found_type;
        if (!mDNSIPPortIsZero(sent->from_port) &&
            dns_asks(sent->bytes, sent->size, found, &found_type) && strcmp(found, name) == 0 &&
            found_type == type)
            return sent;
        free(sent);
    }
    return NULL;
}

/* The message that has to be there, as what follows is its answer. */
static struct sent *must_ask(const char *name, uint16_t type)
{
    struct sent *sent = asked(name, type);

    CHECK(sent != NULL);
    if (sent == NULL) {
        fprintf(stderr, "nobody asked for %s\n", name);
        exit(1);
    }
    return sent;
}

static size_t asked_times(const char *name, uint16_t type)
{
    size_t count = 0;
    struct sent *sent;

    for (; (sent = asked(name, type)) != NULL; count++)
        free(sent);
    return count;
}

static void answer_from(const struct sent *sent, const struct message *message)
{
    world_receive(sent->to.ip.v4.b, 53, mDNSVal16(sent->from_port), false, message->bytes,
                  message->size);
}

/* An address for a name that was asked for, in the way a server gives it. */
static void address(struct message *message, const struct sent *sent, const char *name,
                    uint32_t ttl, uint8_t last)
{
    dns_begin(message, dns_get16(sent->bytes), RESPONSE);
    dns_question(message, name, A);
    dns_a(message, name, ttl, last);
}

static struct message reply;

/* For how long an answer is kept: a quarter longer than its lifetime, for the refresh. */
static uint32_t kept(uint32_t ttl)
{
    ttl += ttl / 4 + 2;
    return ttl > 15 ? ttl : 15;
}

/* ---- one question and one answer ---- */

static void plain(void)
{
    struct ask first, second, third;
    struct sent *sent;
    const size_t sockets = world_sockets;

    start(&first, "www.example.com", A);
    sent = must_ask("www.example.com", A);
    CHECK(memcmp(sent->to.ip.v4.b, world_server, 4) == 0);
    CHECK(mDNSVal16(sent->to_port) == 53);
    CHECK(mDNSVal16(sent->from_port) >= 49152);
    CHECK(dns_get16(sent->bytes) != 0);
    CHECK((dns_get16(sent->bytes + 2) & ~0x0020) == 0x0100); /* a question, recursion wanted */
    CHECK(dns_get16(sent->bytes + 6) == 0 && dns_get16(sent->bytes + 8) == 0);
    CHECK(first.added == 0);

    /* The same question of another program is not a second message. */
    start(&second, "WWW.Example.COM", A);
    CHECK(asked_times("WWW.Example.COM", A) == 0);

    address(&reply, sent, "www.example.com", 300, 7);
    answer_from(sent, &reply);
    world_run(0);
    CHECK(first.added == 1 && first.type == A && first.last[3] == 7 && first.ttl == kept(300));
    CHECK(second.added == 1 && second.last[3] == 7);
    answer_from(sent, &reply); /* twice on the network is once for the program */
    world_run(10);
    CHECK(first.added == 1 && first.removed == 0);
    stop(&first);
    stop(&second);
    world_forget();

    /* From the cache, until the lifetime is over. */
    world_run((mDNSs32)(kept(300) - 100) * 1000);
    start(&third, "www.example.com", A);
    CHECK(third.added == 1 && third.last[3] == 7);
    CHECK(asked_times("www.example.com", A) == 0);
    stop(&third);
    world_run(101 * 1000);
    start(&third, "www.example.com", A);
    CHECK(third.added == 0);
    CHECK(asked_times("www.example.com", A) == 1);
    stop(&third);
    CHECK(world_sockets == sockets);
    free(sent);
}

/* A question that stays open is asked again before its answer is too old. */
static void refresh(void)
{
    struct ask ask;
    struct sent *sent;

    start(&ask, "stay.example.com", A);
    sent = must_ask("stay.example.com", A);
    address(&reply, sent, "stay.example.com", 100, 1);
    answer_from(sent, &reply);
    free(sent);
    world_run((mDNSs32)kept(100) * 780);
    CHECK(asked_times("stay.example.com", A) == 0);
    world_run((mDNSs32)kept(100) * 60);
    sent = must_ask("stay.example.com", A);
    address(&reply, sent, "stay.example.com", 100, 2);
    answer_from(sent, &reply);
    free(sent);
    world_run(2 * 1000);
    CHECK(ask.added == 2 && ask.last[3] == 2 && ask.removed == 1);
    stop(&ask);
}

/* ---- answers that are not ours (RFC 5452) ---- */

static void forged(void)
{
    struct ask ask;
    struct sent *sent;
    uint16_t id, port;

    start(&ask, "bank.example.com", A);
    sent = must_ask("bank.example.com", A);
    id = dns_get16(sent->bytes);
    port = mDNSVal16(sent->from_port);

    for (unsigned bit = 0; bit < 16; bit++) {
        address(&reply, sent, "bank.example.com", 300, 66);
        reply.bytes[bit / 8] ^= (uint8_t)(1 << bit % 8);
        answer_from(sent, &reply);
        address(&reply, sent, "bank.example.com", 300, 66);
        world_receive(world_server, 53, port ^ (uint16_t)(1 << bit), false, reply.bytes,
                      reply.size);
    }
    /* Right id and port, and another question. */
    dns_begin(&reply, id, RESPONSE);
    dns_question(&reply, "other.example.com", A);
    dns_a(&reply, "other.example.com", 300, 66);
    answer_from(sent, &reply);
    world_run(1);
    CHECK(ask.added == 0 && ask.negative == 0);
    stop(&ask);
    start(&ask, "other.example.com", A); /* it is not in the cache either */
    CHECK(ask.added == 0);
    stop(&ask);

    /* A record for a third name beside the right answer is not kept. */
    start(&ask, "bank.example.com", A);
    free(sent);
    sent = must_ask("bank.example.com", A);
    address(&reply, sent, "bank.example.com", 300, 5);
    dns_a(&reply, "victim.example.org", 300, 66);
    answer_from(sent, &reply);
    world_run(0);
    CHECK(ask.added == 1 && ask.last[3] == 5);
    stop(&ask);
    start(&ask, "victim.example.org", A);
    CHECK(ask.added == 0);
    stop(&ask);
    free(sent);

    /* Every question has its own id and port. */
    unsigned same_id = 0, same_port = 0, ports = 0;
    id = 0, port = 0;
    for (int i = 0; i < 100; i++) {
        char name[32];
        snprintf(name, sizeof(name), "n%d.example.com", i);
        start(&ask, name, A);
        sent = must_ask(name, A);
        same_id += dns_get16(sent->bytes) == id;
        same_port += mDNSVal16(sent->from_port) == port;
        ports += mDNSVal16(sent->from_port) != 0;
        id = dns_get16(sent->bytes);
        port = mDNSVal16(sent->from_port);
        free(sent);
        stop(&ask);
    }
    CHECK(same_id == 0 && same_port == 0 && ports == 100);
}

/* ---- an answer that did not fit ---- */

static void truncated(void)
{
    static uint8_t bytes[65536];
    struct ask ask;
    struct sent *sent;
    size_t size;

    start(&ask, "big.example.com", A);
    sent = must_ask("big.example.com", A);
    dns_begin(&reply, dns_get16(sent->bytes), RESPONSE | TRUNCATED);
    dns_question(&reply, "big.example.com", A);
    answer_from(sent, &reply);
    free(sent);
    world_run(1);
    CHECK(ask.added == 0 && ask.negative == 0);
    CHECK(world_connections() == 1);
    world_connect(true);
    size = world_written(bytes, sizeof(bytes));
    CHECK(size > 2 && dns_get16(bytes) == size - 2);
    CHECK(size > 14 && dns_get16(bytes + 2 + 4) == 1);

    /* Its length and its bytes arrive one by one. 200 addresses are more than one datagram. */
    dns_begin(&reply, dns_get16(bytes + 2), RESPONSE);
    dns_question(&reply, "big.example.com", A);
    for (unsigned i = 1; i <= 200; i++)
        dns_a(&reply, "big.example.com", 300, (uint8_t)i);
    world_reply((const uint8_t[]){(uint8_t)(reply.size >> 8)}, 1);
    world_reply((const uint8_t[]){(uint8_t)reply.size}, 1);
    for (size_t i = 0; i < reply.size; i++)
        world_reply(reply.bytes + i, 1);
    world_run(1);
    CHECK(ask.added == 200);
    CHECK(world_connections() == 0);
    stop(&ask);

    /* Refused, ended early, and a length that cannot be. The program is still answered. */
    for (int way = 0; way < 4; way++) {
        char name[32];
        snprintf(name, sizeof(name), "big%d.example.com", way);
        start(&ask, name, A);
        sent = must_ask(name, A);
        dns_begin(&reply, dns_get16(sent->bytes), RESPONSE | TRUNCATED);
        dns_question(&reply, name, A);
        answer_from(sent, &reply);
        free(sent);
        world_run(1);
        CHECK(world_connections() == 1);
        world_connect(way != 0);
        if (way == 1)
            world_hang_up();
        if (way == 2)
            world_reply("\0\13too short..", 13);
        if (way == 3) {
            world_reply("\1\0abc", 5);
            world_hang_up();
        }
        world_run(1);
        CHECK(world_connections() == 0);
        CHECK(ask.added == 0);
        world_forget();
        for (int second = 0; ask.added == 0 && second < 400; second++) {
            world_run(1000);
            if (world_connections() > 0)
                world_connect(true);
            size = world_written(bytes, sizeof(bytes));
            if (size > 0) {
                dns_begin(&reply, dns_get16(bytes + 2), RESPONSE);
                dns_question(&reply, name, A);
                dns_a(&reply, name, 300, 9);
                world_reply((const uint8_t[]){(uint8_t)(reply.size >> 8), (uint8_t)reply.size}, 2);
                world_reply(reply.bytes, reply.size);
            }
            while ((sent = asked(name, A)) != NULL) {
                address(&reply, sent, name, 300, 9);
                answer_from(sent, &reply);
                free(sent);
            }
        }
        world_run(1);
        CHECK(ask.added == 1 && ask.last[3] == 9);
        stop(&ask);
    }
}

/* ---- no such name, no such data (RFC 2308) ---- */

static void negative(void)
{
    for (int kind = 0; kind < 2; kind++) {
        struct ask ask;
        struct sent *sent;

        start(&ask, "no.example.com", A);
        sent = must_ask("no.example.com", A);
        dns_begin(&reply, dns_get16(sent->bytes),
                  (uint16_t)(RESPONSE | (kind == 0 ? NXDOMAIN : 0)));
        dns_question(&reply, "no.example.com", A);
        dns_soa(&reply, "example.com", 900, 120);
        answer_from(sent, &reply);
        free(sent);
        world_run(0);
        CHECK(ask.negative == 1 && ask.added == 0);
        stop(&ask);

        world_run(100 * 1000);
        world_forget();
        start(&ask, "no.example.com", A);
        CHECK(ask.negative == 1 && asked_times("no.example.com", A) == 0);
        stop(&ask);
        world_run(900 * 1000);
        world_forget();
        start(&ask, "no.example.com", A);
        CHECK(ask.negative == 0 && asked_times("no.example.com", A) == 1);
        stop(&ask);
    }
}

/* That a name has no NSEC record says nothing of its address. */
static void negative_nsec(void)
{
    struct ask address_ask, nsec;
    struct sent *sent;

    start(&address_ask, "no.example.com", A);
    start(&nsec, "no.example.com", 47);
    sent = must_ask("no.example.com", 47);
    dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
    dns_question(&reply, "no.example.com", 47);
    answer_from(sent, &reply);
    free(sent);
    world_run(0);
    CHECK(nsec.negative == 1 && nsec.added == 0);
    CHECK(address_ask.negative == 0 && address_ask.added == 0);
    CHECK(address_ask.question.CurrentAnswers == 0);
    stop(&nsec);
    stop(&address_ask);
}

/* ---- aliases ---- */

static void alias(void)
{
    struct ask ask;
    struct sent *sent;

    /* The alias and its target in one message. */
    start(&ask, "a.example.com", A);
    sent = must_ask("a.example.com", A);
    dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
    dns_question(&reply, "a.example.com", A);
    dns_alias(&reply, "a.example.com", 300, "b.example.net");
    dns_alias(&reply, "b.example.net", 300, "c.example.org");
    dns_a(&reply, "c.example.org", 300, 3);
    answer_from(sent, &reply);
    free(sent);
    world_run(1);
    CHECK(ask.type == A && ask.last[3] == 3);
    stop(&ask);

    /* The alias alone: its target is asked for. */
    start(&ask, "d.example.com", A);
    sent = must_ask("d.example.com", A);
    dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
    dns_question(&reply, "d.example.com", A);
    dns_alias(&reply, "d.example.com", 300, "e.example.net");
    answer_from(sent, &reply);
    free(sent);
    world_run(1);
    sent = must_ask("e.example.net", A);
    address(&reply, sent, "e.example.net", 300, 4);
    answer_from(sent, &reply);
    free(sent);
    world_run(1);
    CHECK(ask.type == A && ask.last[3] == 4);
    stop(&ask);

    /* Two aliases that point at each other come to an end. */
    start(&ask, "x.example.com", A);
    for (int i = 0; i < 100; i++) {
        bool any = false;
        for (int which = 0; which < 2; which++) {
            const char *name = which == 0 ? "x.example.com" : "y.example.com";
            if ((sent = asked(name, A)) == NULL)
                continue;
            any = true;
            dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
            dns_question(&reply, name, A);
            dns_alias(&reply, "x.example.com", 300, "y.example.com");
            dns_alias(&reply, "y.example.com", 300, "x.example.com");
            answer_from(sent, &reply);
            free(sent);
        }
        world_run(1);
        CHECK(i < 50 || !any);
    }
    CHECK(ask.last[3] == 0);
    stop(&ask);

    /* To itself. */
    start(&ask, "self.example.com", A);
    sent = must_ask("self.example.com", A);
    dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
    dns_question(&reply, "self.example.com", A);
    dns_alias(&reply, "self.example.com", 300, "self.example.com");
    answer_from(sent, &reply);
    free(sent);
    world_run(1000);
    CHECK(asked_times("self.example.com", A) < 5);
    stop(&ask);
}

/* ---- servers ---- */

static const struct server two_servers[] = {{NULL, {10, 1, 2, 53}}, {NULL, {10, 1, 2, 54}}};
static const struct server by_domain[] = {{NULL, {10, 1, 2, 53}},
                                          {"corp.example", {10, 1, 2, 60}},
                                          {"deep.corp.example", {10, 1, 2, 61}}};
static const struct server other_server[] = {{NULL, {10, 1, 2, 99}}};

static void servers(void)
{
    struct ask ask;
    struct sent *sent;
    bool other = false;

    /* Silence: it is asked again, and then the next one. */
    start(&ask, "slow.example.com", A);
    for (int second = 0; !other && second < 60; second++) {
        while ((sent = asked("slow.example.com", A)) != NULL) {
            if (sent->to.ip.v4.b[3] == 54) {
                other = true;
                address(&reply, sent, "slow.example.com", 300, 8);
                answer_from(sent, &reply);
            }
            free(sent);
        }
        world_run(1000);
    }
    CHECK(other && ask.added == 1 && ask.last[3] == 8);
    stop(&ask);
    world_forget();

    /* A server that says that it failed: the next one at once. */
    world_run(120 * 1000);
    start(&ask, "fail.example.com", A);
    sent = must_ask("fail.example.com", A);
    dns_begin(&reply, dns_get16(sent->bytes), RESPONSE | SERVFAIL);
    dns_question(&reply, "fail.example.com", A);
    answer_from(sent, &reply);
    uint8_t failed = sent->to.ip.v4.b[3];
    free(sent);
    world_run(100);
    sent = must_ask("fail.example.com", A);
    CHECK(sent->to.ip.v4.b[3] != failed);
    free(sent);
    stop(&ask);
}

static void domains(void)
{
    static const struct {
        const char *name;
        uint8_t server;
    } cases[] = {
        {"www.example.com", 53},       {"corp.example", 60},      {"www.corp.example", 60},
        {"www.deep.corp.example", 61}, {"notcorp.example", 53},   {"corp.example.org", 53},
        {"x.Corp.EXAMPLE", 60},        {"deep.corp.example", 61}, {"example", 53},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct ask ask;
        struct sent *sent;
        start(&ask, cases[i].name, A);
        sent = must_ask(cases[i].name, A);
        CHECK(sent->to.ip.v4.b[3] == cases[i].server);
        free(sent);
        stop(&ask);
    }
}

static void changed_server(void)
{
    const struct settings other = {.servers = other_server, .server_count = 1};
    const struct settings none = {.no_server = true};
    struct ask ask;
    struct sent *old, *sent;

    start(&ask, "move.example.com", A);
    old = must_ask("move.example.com", A);
    world_change(&other);
    world_run(2000);
    sent = must_ask("move.example.com", A);
    CHECK(sent->to.ip.v4.b[3] == 99);
    CHECK(dns_get16(sent->bytes) != dns_get16(old->bytes));
    address(&reply, old, "move.example.com", 300, 1); /* too late, from the old one */
    answer_from(old, &reply);
    world_run(1);
    CHECK(ask.added == 0);
    address(&reply, sent, "move.example.com", 300, 2);
    answer_from(sent, &reply);
    world_run(1);
    CHECK(ask.added == 1 && ask.last[3] == 2);
    free(old);
    free(sent);

    /* Without a server the old answer is withdrawn, and nothing is sent. */
    world_forget();
    world_change(&none);
    world_run(2000);
    CHECK(ask.removed == 1);
    CHECK(asked_times("move.example.com", A) == 0);
    stop(&ask);
    start(&ask, "offline.example.com", A);
    world_run(1);
    CHECK(ask.negative == 1 && asked_times("offline.example.com", A) == 0);

    /* And with one the question is asked. */
    world_change(&other);
    world_run(2000);
    CHECK(asked_times("offline.example.com", A) > 0);
    stop(&ask);
}

/* ---- damaged messages ---- */

static void with_cached(void (*use)(mDNS *m, CacheRecord *record))
{
    mDNS *const m = &mDNSStorage;
    mDNSu32 slot;
    CacheGroup *group;
    CacheRecord *record;

    mDNS_Lock(m);
    FORALL_CACHERECORDS(slot, group, record)
    use(m, record);
    mDNS_Unlock(m);
}

/* For the log, which reads the data again. */
static void as_text(mDNS *m, CacheRecord *record)
{
    CHECK(CRDisplayString(m, record)[0] != '\0');
}

/* Gives one answer to a new question; whether the program got an address from it. */
static bool takes(const struct message *message)
{
    struct message *copy = malloc(sizeof(*copy));
    struct ask ask;
    struct sent *sent;
    bool taken;

    start(&ask, "q.example.com", A);
    sent = must_ask("q.example.com", A);
    if (copy == NULL)
        abort();
    *copy = *message;
    if (copy->size >= 2)
        memcpy(copy->bytes, sent->bytes, 2);
    answer_from(sent, copy);
    world_run(0);
    taken = ask.added > 0 && ask.type == A;
    stop(&ask);
    with_cached(mDNS_PurgeCacheResourceRecord); /* nothing of this answer is left for the next */
    world_run(0);
    while (world_connections() > 0)
        world_run(1000);
    world_forget();
    free(sent);
    free(copy);
    return taken;
}

static void damaged(void)
{
    static struct message good, bad;
    size_t name, place;

    dns_begin(&good, 0, RESPONSE);
    dns_question(&good, "q.example.com", A);
    name = good.size;
    dns_put(&good, "\xc0\x0c", 2); /* the name of the question */
    dns_put16(&good, A);
    dns_put16(&good, IN);
    dns_put32(&good, 60);
    dns_put16(&good, 4);
    place = good.size;
    dns_put(&good, "\xc6\x33\x64\x01", 4);
    good.bytes[7] = 1;
    CHECK(takes(&good));

    /* Cut at every place: never an answer. */
    for (size_t size = 0; size < good.size; size++) {
        bad = good;
        bad.size = size;
        CHECK(!takes(&bad));
    }

    /* Names that do not end: to themselves, forward, past the end, into the header. */
    for (unsigned target = 0; target < 0x4000; target += target < 64 ? 1 : 97) {
        bool right = target == 12;
        bad = good;
        bad.bytes[name] = (uint8_t)(0xc0 | target >> 8);
        bad.bytes[name + 1] = (uint8_t)target;
        CHECK(takes(&bad) == right);
    }
    /* A chain of pointers, each to the one before it. */
    bad = good;
    for (int i = 0; i < 400; i++)
        dns_put16(&bad, (uint16_t)(0xc000 | (i == 0 ? name : bad.size - 2)));
    CHECK(takes(&bad)); /* after the answer it does not matter */
    bad.bytes[7] = 2;
    takes(&bad);

    /* Labels of kinds that do not exist. */
    for (unsigned kind = 0x40; kind < 0xc0; kind++) {
        bad = good;
        bad.bytes[name] = (uint8_t)kind;
        CHECK(!takes(&bad));
    }

    /* An address of every other size, and sizes that the message does not have. */
    for (unsigned size = 0; size < 65536; size += size < 300 ? 1 : 1021) {
        bad = good;
        bad.bytes[place - 2] = (uint8_t)(size >> 8);
        bad.bytes[place - 1] = (uint8_t)size;
        CHECK(takes(&bad) == (size == 4));
    }

    /* More records than there are. What is there may be taken. */
    for (int section = 0; section < 4; section++)
        for (unsigned count = 2; count < 65536; count = count * 3 + 1) {
            bad = good;
            bad.bytes[4 + 2 * section] = (uint8_t)(count >> 8);
            bad.bytes[5 + 2 * section] = (uint8_t)count;
            takes(&bad);
        }

    /* Each byte with each of its bits changed. No crash, and nothing is left behind. */
    for (size_t i = 2; i < good.size; i++)
        for (unsigned bit = 0; bit < 8; bit++) {
            bad = good;
            bad.bytes[i] ^= (uint8_t)(1 << bit);
            takes(&bad);
        }
    CHECK(takes(&good));
}

/* Each kind of data that the core knows, cut and too long. */
static void data_sizes(void)
{
    enum { LAST = 260, TIME_SINCE_RECEIVED = 65323 }; /* one that is not registered */
    unsigned asked_types = 0;

    for (unsigned type = 1; type <= TIME_SINCE_RECEIVED;
         type = type == LAST ? TIME_SINCE_RECEIVED : type + 1)
        for (unsigned size = 0; size < 40; size++) {
            struct ask ask;
            struct sent *sent;
            size_t place;
            start(&ask, "q.example.com", (uint16_t)type);
            sent = asked("q.example.com", (uint16_t)type);
            if (sent == NULL) { /* not a type to ask for */
                stop(&ask);
                break;
            }
            dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
            dns_question(&reply, "q.example.com", (uint16_t)type);
            place = dns_record(&reply, ANSWER, "q.example.com", (uint16_t)type, IN, 1);
            for (unsigned i = 0; i < size; i++)
                dns_put(&reply, (const uint8_t[]){(uint8_t)(i % 7 == 0 ? 3 : 0)}, 1);
            dns_end(&reply, place);
            answer_from(sent, &reply);
            world_run(0);
            with_cached(as_text);
            stop(&ask);
            free(sent);
            with_cached(mDNS_PurgeCacheResourceRecord);
            world_run(0);
            world_forget();
            asked_types += size == 0;
        }
    CHECK(asked_types > 250);
    CHECK(world_connections() == 0);
}

/* ---- multicast (RFC 6762) ---- */

static const uint8_t neighbour[4] = {10, 1, 2, 77};

/* The next multicast message that has the label in front of ".local" somewhere. */
static struct sent *multicast(const char *name, bool response)
{
    uint8_t label[64];
    struct sent *sent;

    label[0] = (uint8_t)strcspn(name, ".");
    memcpy(label + 1, name, label[0]);
    while ((sent = world_sent()) != NULL) {
        bool is_response = sent->size >= 12 && (sent->bytes[2] & 0x80) != 0;
        if (mDNSVal16(sent->to_port) == 5353 && is_response == response &&
            memmem(sent->bytes, sent->size, label, label[0] + 1U) != NULL)
            return sent;
        free(sent);
    }
    return NULL;
}

static void link_names(void)
{
    struct ask ask;
    struct sent *sent;

    world_run(10 * 1000);
    world_forget();
    start(&ask, "printer.local", A);
    world_run(1000);
    sent = multicast("printer.local", false);
    CHECK(sent != NULL);
    if (sent == NULL)
        return;
    CHECK(sent->to.type == mDNSAddrType_IPv4
              ? memcmp(sent->to.ip.v4.b, (const uint8_t[]){224, 0, 0, 251}, 4) == 0
              : sent->to.ip.v6.b[0] == 0xff && sent->to.ip.v6.b[15] == 0xfb);
    CHECK(dns_get16(sent->bytes) == 0);
    free(sent);

    dns_begin(&reply, 0, AUTHORITATIVE);
    size_t place = dns_record(&reply, ANSWER, "printer.local", A, IN | FLUSH, 120);
    dns_put(&reply, neighbour, 4);
    dns_end(&reply, place);
    world_receive(neighbour, 5353, 5353, true, reply.bytes, reply.size);
    world_run(0);
    CHECK(ask.added == 1 && memcmp(ask.last, neighbour, 4) == 0);

    /* It says good-bye, with a lifetime of zero: gone after a second (10.1). */
    place = 0;
    dns_begin(&reply, 0, AUTHORITATIVE);
    place = dns_record(&reply, ANSWER, "printer.local", A, IN | FLUSH, 0);
    dns_put(&reply, neighbour, 4);
    dns_end(&reply, place);
    world_receive(neighbour, 5353, 5353, true, reply.bytes, reply.size);
    world_run(1500);
    CHECK(ask.removed == 1);
    stop(&ask);

    /* A name of the link is not asked of a DNS server. */
    CHECK(asked_times("printer.local", A) == 0);
}

static unsigned service_gone;

static void service_event(mDNS *m, ServiceRecordSet *set, mStatus result)
{
    (void)m, (void)set;
    service_gone += result == mStatus_MemFree;
}

static void own_name(void)
{
    static ServiceRecordSet service;
    domainlabel instance;
    domainname type, domain;
    struct sent *sent;
    int probes = 0;
    size_t place;

    /* The name of the machine is for its services: without one it is not announced. */
    world_run(5000);
    CHECK(multicast("test-machine.local", false) == NULL);
    MakeDomainLabelFromLiteralString(&instance, "Files");
    MakeDomainNameFromDNSNameString(&type, "_test._tcp");
    MakeDomainNameFromDNSNameString(&domain, "local");
    CHECK(mDNS_RegisterService(&mDNSStorage, &service, &instance, &type, &domain, NULL,
                               mDNSOpaque16fromIntVal(80), NULL, NULL, 0, NULL, 0,
                               mDNSInterface_Any, service_event, NULL, 0) == mStatus_NoError);

    /* Three questions whether someone has the name, and then it is announced (8.1, 8.3). */
    for (int step = 0; step < 100; step++) {
        world_run(50);
        while ((sent = multicast("test-machine.local", false)) != NULL) {
            probes++;
            CHECK(dns_get16(sent->bytes + 8) > 0); /* with what it would say */
            free(sent);
        }
    }
    CHECK(probes >= 3);

    /* It answers who asks. */
    world_forget();
    dns_begin(&reply, 0, 0);
    dns_question(&reply, "test-machine.local", A);
    world_receive(neighbour, 5353, 5353, true, reply.bytes, reply.size);
    world_run(1000);
    sent = multicast("test-machine.local", true);
    CHECK(sent != NULL);
    free(sent);

    /* Another one claims it: it takes the next name (9). */
    for (int i = 0; i < 20; i++) {
        dns_begin(&reply, 0, AUTHORITATIVE);
        place = dns_record(&reply, ANSWER, "test-machine.local", A, IN | FLUSH, 120);
        dns_put(&reply, neighbour, 4);
        dns_end(&reply, place);
        world_receive(neighbour, 5353, 5353, true, reply.bytes, reply.size);
        world_run(200);
    }
    world_run(5000);
    CHECK(mDNSStorage.hostlabel.c[0] == 14 &&
          memcmp(mDNSStorage.hostlabel.c + 1, "test-machine-2", 14) == 0);
    service_gone = 0;
    mDNS_DeregisterService(&mDNSStorage, &service);
    world_run(5000);
    CHECK(service_gone == 1);
}

static unsigned record_gone;

static void record_event(mDNS *m, AuthRecord *record, mStatus result)
{
    (void)m, (void)record;
    record_gone += result == mStatus_MemFree;
}

/* How often a record with this time is said in a minute, when nobody asks. */
static unsigned announced(mDNSu32 ttl)
{
    static AuthRecord record;
    struct sent *sent;
    unsigned count = 0;

    world_run(10 * 1000);
    world_forget();
    mDNS_SetupResourceRecord(&record, NULL, mDNSInterface_Any, A, ttl, kDNSRecordTypeShared,
                             AuthRecordAny, record_event, NULL);
    MakeDomainNameFromDNSNameString(&record.namestorage, "lamp.local");
    memcpy(record.resrec.rdata->u.ipv4.b, neighbour, 4);
    CHECK(mDNS_Register(&mDNSStorage, &record) == mStatus_NoError);
    for (int i = 0; i < 600; i++) {
        world_run(100);
        while ((sent = multicast("lamp.local", true)) != NULL) {
            count += sent->to.type == mDNSAddrType_IPv4;
            free(sent);
        }
    }
    record_gone = 0;
    CHECK(mDNS_Deregister(&mDNSStorage, &record) == mStatus_NoError);
    world_run(5000);
    CHECK(record_gone == 1);
    return count;
}

/* The daemon hears its own messages, and what it hears is no longer than 4,500 seconds. */
static void long_times(void)
{
    const unsigned usual = announced(120);

    CHECK(usual > 1 && usual <= 8);
    CHECK(announced(4500) == usual);
    CHECK(announced(9002) == usual);
    CHECK(announced(0x7fffffff) == usual);
    CHECK(announced(0xffffffff) == usual);
}

/* ---- the router (RFC 6886) ---- */

static unsigned mapped;
static mStatus mapping_result;

static void mapping_event(mDNS *m, NATTraversalInfo *mapping)
{
    (void)m;
    mapped++;
    mapping_result = mapping->Result;
}

static void router(void)
{
    static const uint8_t address[4] = {10, 1, 2, 1};
    static NATTraversalInfo mapping;
    uint8_t bytes[16] = {0, 0, 0, 0, 0, 0, 0, 1};

    memset(&mapping, 0, sizeof(mapping));
    mapping.Protocol = NATOp_MapTCP;
    mapping.IntPort = mDNSOpaque16fromIntVal(80);
    mapping.RequestedPort = mDNSOpaque16fromIntVal(80);
    mapping.NATLease = 3600;
    mapping.clientCallback = mapping_event;
    mapped = 0;
    CHECK(mDNS_StartNATOperation(&mDNSStorage, &mapping) == mStatus_NoError);
    world_run(100);

    /* Errors, and good answers that are not whole, of every size that there is. */
    for (size_t size = 0; size < sizeof(bytes); size++)
        for (int kind = 0; kind < 3; kind++)
            for (uint8_t error = 0; error < 7; error++) {
                bytes[1] = (uint8_t)(0x80 | kind);
                bytes[3] = error;
                world_receive(address, 5351, 5350, false, bytes, size);
                world_run(0);
            }
    CHECK(mDNSIPPortIsZero(mapping.ExternalPort));

    /* Its own address, and the port for an hour. */
    bytes[1] = 0x80, bytes[3] = 0;
    memcpy(bytes + 8, "\xc6\x33\x64\7", 4);
    world_receive(address, 5351, 5350, false, bytes, 12);
    bytes[1] = 0x82;
    memcpy(bytes + 8, "\0\x50\x1f\x90\0\0\x0e\x10", 8);
    world_receive(address, 5351, 5350, false, bytes, 16);
    world_run(1000);
    CHECK(mapped > 0 && mapping_result == mStatus_NoError);
    CHECK(mDNSVal16(mapping.ExternalPort) == 8080);
    CHECK(memcmp(mapping.ExternalAddress.b, "\xc6\x33\x64\7", 4) == 0);
    mDNS_StopNATOperation(&mDNSStorage, &mapping);
}

/* ---- */

static void nothing(void)
{
    world_run(60 * 1000);
}

static void cycle(void (*test)(void), const struct settings *settings, mDNSs32 clock)
{
    world_open(settings, clock);
    test();
    world_close();
    CHECK(world_blocks == 0);
    CHECK(world_sockets == 0);
    CHECK(world_watched == 0);
}

/* ---- what the fuzzer starts from: see its steps ---- */

static void seed(const char *folder, const char *name, const uint8_t *front, size_t size,
                 uint8_t step, const struct message *message)
{
    const uint8_t head[] = {step, (uint8_t)(message->size >> 8), (uint8_t)message->size};
    const uint8_t back[] = {6, 200, 6, 10};
    char path[4096];
    FILE *file;

    snprintf(path, sizeof(path), "%s/%s", folder, name);
    file = fopen(path, "wb");
    if (file == NULL || fwrite(front, 1, size, file) != size ||
        fwrite(head, 1, sizeof(head), file) != sizeof(head) ||
        fwrite(message->bytes, 1, message->size, file) != message->size ||
        fwrite(back, 1, sizeof(back), file) != sizeof(back) || fclose(file) != 0) {
        perror(path);
        exit(1);
    }
}

static void seeds(const char *folder)
{
    static const struct {
        uint16_t type;
        const char *bytes;
        size_t size;
    } data[] = {{A, "\1\2\3\4", 4},
                {AAAA, "\x20\1\xd\xb8\0\0\0\0\0\0\0\0\0\0\0\1", 16},
                {PTR, "\1b\7example\3com", 15},
                {TXT, "\3a=b\4cd=e", 9},
                {SRV, "\0\1\0\2\0\120\1h\5local", 15},
                {CNAME, "\1b\7example\3com", 15},
                {47, "\1b\7example\3com\0\6\100\0\0\0\0\3", 23},
                {43, "\0\1\10\2abcdefghabcdefghabcdefghabcdefgh", 36},
                {64, "\0\1\0\0\1\0\3\2h2", 10},
                {65323, "\0\0\0\5", 4}};
    static struct message message;
    char name[32];

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {
        /* A question for a.example.com of this type, and its answer. */
        uint8_t place = (uint8_t[]){0, 1, 2, 3, 4, 5, 9, 10, 13, 14}[i];
        const uint8_t front[] = {0, 4, 0, place, 1};
        dns_begin(&message, 0, RESPONSE);
        dns_question(&message, "a.example.com", data[i].type);
        size_t record = dns_record(&message, ANSWER, "a.example.com", data[i].type, IN, 60);
        dns_put(&message, data[i].bytes, data[i].size);
        dns_end(&message, record);
        snprintf(name, sizeof(name), "answer-%u", data[i].type);
        seed(folder, name, front, sizeof(front), 0, &message);

        /* The same on the link, for a name there, while a service is offered. */
        const uint8_t link[] = {0, 7, 8, 6, 200, 4, 2 << 3, place, 0, 6, 10};
        dns_begin(&message, 0, AUTHORITATIVE);
        record = dns_record(&message, ANSWER, "_x._tcp.local", data[i].type, IN, 60);
        dns_put(&message, data[i].bytes, data[i].size);
        dns_end(&message, record);
        snprintf(name, sizeof(name), "link-%u", data[i].type);
        seed(folder, name, link, sizeof(link), 1, &message);
    }
    /* The data of every other kind of record: numbers, two names, and bytes. */
    for (uint16_t type = 1; type < 70; type++) {
        const uint8_t any[] = {0, 4, 0, 0, 8 << 2 | 1};
        dns_begin(&message, 0, RESPONSE);
        dns_question(&message, "a.example.com", A);
        for (size_t front = 0; front < 3; front++) {
            size_t record = dns_record(&message, ANSWER, "a.example.com", type, IN, 60);
            dns_put(&message, "\0\1\0\2\0\3\0\0\0\4\0\0\0\5\0\0\0\6", (size_t[]){0, 2, 18}[front]);
            dns_name(&message, "b.example.com");
            dns_name(&message, "c.example.com");
            dns_put(&message, "0123456789abcdefghijklmnopqrstuvwxyz", front == 1 ? 0 : 20);
            dns_end(&message, record);
        }
        snprintf(name, sizeof(name), "data-%u", type);
        seed(folder, name, any, sizeof(any), 0, &message);
    }
    /* The options of EDNS that the core knows, in an answer and in a question. */
    for (uint16_t flags = 0; flags < 2; flags++) {
        static const uint8_t options[] = {0, 1, 0, 18,   0,    1,  0,  3, 0, 0, 1, 2, 3, 4,  5,
                                          6, 7, 8, 0,    0,    14, 16, 0, 2, 0, 4, 0, 0, 14, 16,
                                          0, 4, 0, 14,   0,    1,  1,  2, 3, 4, 5, 6, 1, 2,  3,
                                          4, 5, 6, 0xfd, 0xe9, 0,  5,  1, 0, 0, 0, 1};
        dns_begin(&message, 0, flags ? AUTHORITATIVE : 0);
        dns_question(&message, "_x._tcp.local", PTR);
        size_t record = dns_record(&message, ADDITIONAL, "", 41, 1440, 0);
        dns_put(&message, options, sizeof(options));
        dns_end(&message, record);
        seed(folder, flags ? "options-answer" : "options-question",
             (const uint8_t[]){0, 7, 8, 6, 200}, 5, 1, &message);
    }
    /* A port from the router, in the newer way (RFC 6887). */
    message.size = 0;
    dns_put(&message, (const uint8_t[60]){2, 0x81, 0, 0, 0, 0, 14, 16, 0, 0, 0, 1, [36] = 6}, 60);
    seed(folder, "router-map", (const uint8_t[]){0, 7, 8}, 3, 8, &message);
    dns_begin(&message, 0, 0);
    dns_question(&message, "_x._tcp.local", PTR);
    dns_question(&message, "test-machine.local", 255);
    seed(folder, "question", (const uint8_t[]){0, 7, 8, 6, 200}, 5, 1, &message);
    dns_begin(&message, 0, RESPONSE | NXDOMAIN);
    dns_question(&message, "a.example.com", A);
    dns_soa(&message, "example.com", 60, 60);
    seed(folder, "missing", (const uint8_t[]){0, 4, 0, 0, 1}, 5, 0, &message);
    dns_begin(&message, 0, RESPONSE | TRUNCATED);
    dns_question(&message, "a.example.com", A);
    seed(folder, "truncated", (const uint8_t[]){0, 4, 0, 0, 1}, 5, 0, &message);
    message.size = 0;
    dns_put(&message, "\0\x80\0\0\0\0\0\1\xc6\x33\x64\1", 12); /* a router's own address */
    seed(folder, "router", (const uint8_t[]){0, 7, 8}, 3, 8, &message);
}

int main(int count, char **words)
{
    const struct settings two = {.servers = two_servers, .server_count = 2};
    const struct settings split = {.servers = by_domain, .server_count = 3};
    const mDNSs32 clocks[] = {1000, 0x7fffffff - 2000};

    if (count == 3) {
        seeds(words[2]);
        return 0;
    }
    cycle(nothing, NULL, clocks[0]);
    for (int i = 0; i < 2; i++) {
        cycle(plain, NULL, clocks[i]);
        cycle(refresh, NULL, clocks[i]);
        cycle(forged, NULL, clocks[i]);
        cycle(truncated, NULL, clocks[i]);
        cycle(negative, NULL, clocks[i]);
        cycle(negative_nsec, NULL, clocks[i]);
        cycle(alias, NULL, clocks[i]);
        cycle(servers, &two, clocks[i]);
        cycle(domains, &split, clocks[i]);
        cycle(changed_server, NULL, clocks[i]);
        cycle(link_names, NULL, clocks[i]);
        cycle(own_name, NULL, clocks[i]);
        cycle(long_times, NULL, clocks[i]);
        cycle(router, NULL, clocks[i]);
    }
    cycle(damaged, NULL, clocks[0]);
    cycle(data_sizes, NULL, clocks[0]);
    return finish("core");
}
