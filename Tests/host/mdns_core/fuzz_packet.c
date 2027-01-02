/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Messages from the network for the core of mDNSResponder, while questions are open and
 * names are registered: answers of a DNS server with the right id, over UDP and TCP,
 * messages on the link, time that passes, and servers that change.
 */

#include "DNSCommon.h"
#include "dns.h"
#include "fuzz.h"

static const char *const names[] = {
    "a.example.com", "b.example.com", "_x._tcp.local",  "h.local", "1.100.51.198.in-addr.arpa",
    "short",         "example.com",   "I._x._tcp.local"};
static const uint16_t types[] = {A,   AAAA, PTR, TXT, SRV, CNAME, SOA,   NS,
                                 255, 47,   43,  46,  48,  64,    65323, 41};

static struct {
    DNSQuestion question;
    bool active;
} questions[8];
static ServiceRecordSet service;
static bool registered;

static void answered(mDNS *m, DNSQuestion *question, const ResourceRecord *record, QC_result what)
{
    char text[MaxMsg];

    (void)m, (void)question, (void)what;
    GetRRDisplayString_rdb(record, &record->rdata->u, text);
}

static void service_event(mDNS *m, ServiceRecordSet *set, mStatus result)
{
    if (result == mStatus_NameConflict)
        mDNS_RenameAndReregisterService(m, set, NULL);
    else if (result == mStatus_MemFree)
        registered = false;
}

static void start(size_t which, uint8_t name, uint8_t type, uint8_t flags)
{
    DNSQuestion *question = &questions[which].question;
    domainname domain;

    if (questions[which].active)
        mDNS_StopQuery(&mDNSStorage, question);
    memset(question, 0, sizeof(*question));
    MakeDomainNameFromDNSNameString(&domain, names[name % 8]);
    mDNS_SetupQuestion(question, mDNSInterface_Any, &domain, types[type % 16], answered, NULL);
    question->ReturnIntermed = flags & 1;
    question->LongLived = flags >> 1 & 1;
    question->ExpectUnique = flags >> 2 & 1;
    question->AppendSearchDomains = flags >> 3 & 1;
    question->SuppressUnusable = flags >> 4 & 1;
    question->TimeoutQuestion = flags >> 5 & 1;
    questions[which].active = mDNS_StartQuery(&mDNSStorage, question) == mStatus_NoError;
}

static void serve_link(void)
{
    domainlabel instance;
    domainname type, domain;

    if (registered)
        return;
    MakeDomainLabelFromLiteralString(&instance, "I");
    MakeDomainNameFromDNSNameString(&type, "_x._tcp");
    MakeDomainNameFromDNSNameString(&domain, "local");
    registered = mDNS_RegisterService(&mDNSStorage, &service, &instance, &type, &domain, NULL,
                                      mDNSOpaque16fromIntVal(80), NULL, NULL, 0, NULL, 0,
                                      mDNSInterface_Any, service_event, NULL, 0) == mStatus_NoError;
}

/* The message with the id and to the port of the question that was asked last. */
static void answer(struct input message)
{
    uint8_t copy[65536];
    uint16_t port = 50000;
    struct sent *sent;

    if (message.size > 0)
        memcpy(copy, message.bytes, message.size);
    for (size_t i = 0; i < 8; i++)
        if (questions[i].active && questions[i].question.LocalSocket != NULL) {
            port = mDNSVal16(*(const mDNSIPPort *)questions[i].question.LocalSocket);
            if (message.size >= 2)
                memcpy(copy, questions[i].question.TargetQID.b, 2);
        }
    while ((sent = world_sent()) != NULL) {
        if (!mDNSIPPortIsZero(sent->from_port)) {
            port = mDNSVal16(sent->from_port);
            if (message.size >= 2)
                memcpy(copy, sent->bytes, 2);
        }
        free(sent);
    }
    world_receive(world_server, 53, port, false, copy, message.size);
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    static const struct server servers[] = {{NULL, {10, 1, 2, 53}}, {"com", {10, 1, 2, 54}}};
    static const char *const search[] = {"example.com"};
    const struct settings settings[] = {{0},
                                        {.servers = servers, .server_count = 2},
                                        {.no_server = true},
                                        {.search = search, .search_count = 1}};
    struct input input = {bytes, size};
    uint8_t which = next(&input), type;

    world_open(&settings[which % 4], which & 4 ? 0x7fffffff - 1000 : 1000);
    start(0, which >> 3, which >> 4, which >> 2);
    world_run(0);
    for (int step = 0; step < 64 && input.size > 0; step++) {
        switch (next(&input) % 9) {
        case 0:
            answer(block(&input));
            break;
        case 1: {
            struct input message = block(&input);
            world_receive((const uint8_t[]){10, 1, 2, 77}, 5353, 5353, true, message.bytes,
                          message.size);
            break;
        }
        case 2: {
            struct input message = block(&input);
            world_receive((const uint8_t[]){10, 1, 2, 77}, 40000, 5353, false, message.bytes,
                          message.size);
            break;
        }
        case 3: {
            struct input message = block(&input);
            world_connect(true);
            world_reply(message.bytes, message.size);
            break;
        }
        case 4:
            which = next(&input);
            type = next(&input);
            start(which % 8, which >> 3, type, next(&input));
            break;
        case 5:
            which = next(&input) % 8;
            if (questions[which].active)
                mDNS_StopQuery(&mDNSStorage, &questions[which].question);
            questions[which].active = false;
            break;
        case 6:
            which = next(&input);
            world_run(which < 128 ? which * 8 : (which - 127) * 2000);
            break;
        case 7:
            which = next(&input);
            if (which & 8)
                serve_link();
            else if (which & 16)
                world_hang_up();
            else if (which & 32)
                world_connect(false);
            else
                world_change(&settings[which % 4]);
            break;
        case 8: {
            /* From the router: answers about ports (RFC 6886, RFC 6887). */
            struct input message = block(&input);
            world_receive((const uint8_t[]){10, 1, 2, 1}, 5351, 5350, false, message.bytes,
                          message.size);
            break;
        }
        }
        world_run(0);
    }
    for (size_t i = 0; i < 8; i++) {
        if (questions[i].active)
            mDNS_StopQuery(&mDNSStorage, &questions[i].question);
        questions[i].active = false;
    }
    if (registered)
        mDNS_DeregisterService(&mDNSStorage, &service);
    world_run(0);
    finish();
    registered = false;
    return 0;
}
