/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * configd's three lists of resolvers in the core (the table in Docs/spec/name-lookup.md),
 * and what a change does to what does not change.
 */

#include <malloc.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "config.h"
#include "loop.h"
#include "machine.h"
#include "platform.h"
#include "release.h"
#include "settings.h"
#include "uDNS.h"
#include "uds_daemon.h"

extern SearchListElem *SearchList;

enum { CACHE = 50 };

static CacheEntity cache[CACHE];
static uint64_t generation = 100;

/* ---- the core as text, one line for each server, domain of multicast and search domain ---- */

static const char *scope_name(ScopeType scope)
{
    return scope == kScopeNone ? "any" : scope == kScopeInterfaceID ? "interface" : "service";
}

static const char *text_of(const domainname *domain)
{
    static char name[MAX_ESCAPED_DOMAIN_NAME];

    ConvertDomainNameToCString(domain, name);
    return name;
}

static const char *state(void)
{
    static char text[16384];
    size_t size = 0;

    text[0] = 0;
    for (const DNSServer *one = mDNSStorage.DNSServers; one != NULL; one = one->next)
        size += (size_t)mDNS_snprintf(
            text + size, (mDNSu32)(sizeof(text) - size), "%s %s %#a:%d on %u for %d: %d s%s%s\n",
            scope_name(one->scopeType), text_of(&one->domain), &one->addr, mDNSVal16(one->port),
            interface_index(one->interface), one->serviceID, one->timeout, one->usableA ? " a" : "",
            one->usableAAAA ? " aaaa" : "");
    for (const McastResolver *one = mDNSStorage.McastResolvers; one != NULL; one = one->next)
        size += (size_t)mDNS_snprintf(text + size, (mDNSu32)(sizeof(text) - size),
                                      "multicast %s: %d s\n", text_of(&one->domain), one->timeout);
    for (const SearchListElem *one = SearchList; one != NULL; one = one->next)
        size +=
            (size_t)mDNS_snprintf(text + size, (mDNSu32)(sizeof(text) - size), "search %s on %u\n",
                                  text_of(&one->domain), interface_index(one->InterfaceID));
    return text;
}

static void is(const char *wanted, int line)
{
    const char *found = state();

    check(strcmp(found, wanted) == 0, __FILE__, line, "the state of the core");
    if (strcmp(found, wanted) != 0)
        fprintf(stderr, "wanted:\n%sfound:\n%s", wanted, found);
}

#define IS(wanted) is(wanted, __LINE__)

static void use(dns_config_t *config)
{
    config_free(settings_take(&mDNSStorage, config));
}

/* One resolver that is all there is. */
static void only(int list, struct resolver resolver)
{
    dns_config_t *config = config_new(++generation);

    config_add(config, list, resolver);
    use(config);
}

/* ---- the table ---- */

static void table(void)
{
    dns_config_t *config;

    IS("");
    /* What is left out has the usual value. */
    only(ANY_LIST, (struct resolver){.servers = "192.0.2.53", .flags = BOTH});
    IS("any . 192.0.2.53:53 on 0 for 0: 30 s a aaaa\n");
    only(ANY_LIST, (struct resolver){.domain = "", .servers = "192.0.2.53 2001:db8::53"});
    IS("any . 192.0.2.53:53 on 0 for 0: 30 s\n"
       "any . 2001:db8::53:53 on 0 for 0: 0 s\n");
    only(ANY_LIST, (struct resolver){.domain = "corp.example",
                                     .servers = "192.0.2.1 192.0.2.2",
                                     .port = 5300,
                                     .timeout = 7,
                                     .index = 4,
                                     .flags = DNS_RESOLVER_FLAGS_REQUEST_A_RECORDS});
    IS("any corp.example. 192.0.2.1:5300 on 4 for 0: 7 s a\n"
       "any corp.example. 192.0.2.2:5300 on 4 for 0: 0 s a\n");
    /* A server of another family is passed over, and the time goes to the first that counts. */
    only(ANY_LIST, (struct resolver){.servers = "- 192.0.2.2",
                                     .flags = DNS_RESOLVER_FLAGS_REQUEST_AAAA_RECORDS});
    IS("any . 192.0.2.2:53 on 0 for 0: 30 s aaaa\n");

    /* The lists for questions on an interface and of a service. */
    only(SCOPED_LIST,
         (struct resolver){.servers = "192.0.2.3", .index = 5, .service = 9, .flags = BOTH});
    IS("interface . 192.0.2.3:53 on 5 for 0: 30 s a aaaa\n");
    only(SERVICE_LIST, (struct resolver){.servers = "192.0.2.4",
                                         .search = "nobody.example",
                                         .index = 5,
                                         .service = 9,
                                         .flags = BOTH});
    IS("service . 192.0.2.4:53 on 5 for 9: 30 s a aaaa\n");

    /* By search_order, and in the order of the list where that is the same. */
    config = config_new(++generation);
    config_add(config, ANY_LIST, (struct resolver){.servers = "192.0.2.1", .order = 300});
    config_add(config, ANY_LIST, (struct resolver){.servers = "192.0.2.2", .order = 200});
    config_add(config, ANY_LIST, (struct resolver){.servers = "192.0.2.3", .order = 300});
    config_add(config, ANY_LIST, (struct resolver){.servers = "192.0.2.4", .order = 100});
    use(config);
    IS("any . 192.0.2.4:53 on 0 for 0: 30 s\nany . 192.0.2.2:53 on 0 for 0: 30 s\n"
       "any . 192.0.2.1:53 on 0 for 0: 30 s\nany . 192.0.2.3:53 on 0 for 0: 30 s\n");

    /* Domains that are asked by multicast, as configd publishes them. */
    config = config_new(++generation);
    config_add(config, ANY_LIST,
               (struct resolver){.domain = "local", .options = "mdns", .timeout = 5});
    config_add(config, ANY_LIST,
               (struct resolver){.domain = "254.169.in-addr.arpa",
                                 .servers = "224.0.0.251",
                                 .options = "mdns",
                                 .port = 5353,
                                 .timeout = 2});
    use(config);
    IS("multicast local.: 5 s\nmulticast 254.169.in-addr.arpa.: 2 s\n");
    /* Neither a server nor multicast: nobody to ask. */
    only(ANY_LIST, (struct resolver){.domain = "x.example"});
    IS("");
    only(ANY_LIST, (struct resolver){.domain = "x.example", .servers = "192.0.2.1", .port = 5353});
    IS("");

    /* Search domains: in order, once each, and with their interface. */
    config = config_new(++generation);
    config_add(config, ANY_LIST, (struct resolver){.search = "one.example two.example"});
    config_add(config, ANY_LIST, (struct resolver){.search = "three.example"});
    config_add(config, SCOPED_LIST, (struct resolver){.search = "one.example", .index = 5});
    use(config);
    IS("search one.example. on 0\nsearch two.example. on 0\nsearch three.example. on 0\n"
       "search one.example. on 5\n");
    only(ANY_LIST, (struct resolver){.search = "a.example b.example a.example"});
    IS("search b.example. on 0\nsearch a.example. on 0\n");
}

/* Names that are none. */
static void damaged(void)
{
    char longest[300];

    memset(longest, 'x', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = 0;
    only(ANY_LIST, (struct resolver){.domain = longest, .servers = "192.0.2.1"});
    IS("");
    only(ANY_LIST, (struct resolver){.servers = "192.0.2.1", .search = longest});
    IS("any . 192.0.2.1:53 on 0 for 0: 30 s\n");
    only(ANY_LIST, (struct resolver){.servers = "192.0.2.1", .search = "a..b ok.example"});
    IS("any . 192.0.2.1:53 on 0 for 0: 30 s\nsearch ok.example. on 0\n");
    use(NULL);
    IS("");
}

/* ---- changes ---- */

static void nobody(mDNS *m, DNSQuestion *question, const ResourceRecord *record, QC_result what)
{
    (void)m, (void)question, (void)record, (void)what;
}

static dns_config_t *two_servers(uint64_t number, const char *second)
{
    dns_config_t *config = config_new(number);

    config_add(config, ANY_LIST, (struct resolver){.servers = "127.0.0.1", .port = 9});
    config_add(config, ANY_LIST, (struct resolver){.domain = "b.example", .servers = second});
    return config;
}

static void changes(void)
{
    dns_config_t *first = two_servers(++generation, "127.0.0.2"), *same, *next;
    const DNSServer *kept;
    DNSQuestion question;
    domainname name;
    mDNSOpaque16 id;
    mDNSu32 group;

    use(first);
    kept = mDNSStorage.DNSServers;
    memset(&question, 0, sizeof(question));
    MakeDomainNameFromDNSNameString(&name, "x.a.example");
    mDNS_SetupQuestion(&question, mDNSInterface_Any, &name, kDNSType_A, nobody, NULL);
    CHECK(mDNS_StartQuery(&mDNSStorage, &question) == mStatus_NoError);
    id = question.TargetQID;
    CHECK(question.qDNSServer == kept);

    /* The same number: the new ones come straight back, and nothing is touched. */
    same = two_servers(generation, "127.0.0.3");
    CHECK(settings_take(&mDNSStorage, same) == same);
    config_free(same);
    IS("any . 127.0.0.1:9 on 0 for 0: 30 s\nany b.example. 127.0.0.2:53 on 0 for 0: 30 s\n");

    /* Another server for another domain: this question goes on with the one it has. */
    next = two_servers(++generation, "127.0.0.3");
    CHECK(settings_take(&mDNSStorage, next) == first);
    config_free(first);
    IS("any . 127.0.0.1:9 on 0 for 0: 30 s\nany b.example. 127.0.0.3:53 on 0 for 0: 30 s\n");
    CHECK(mDNSStorage.DNSServers == kept && question.qDNSServer == kept);
    CHECK(mDNSSameOpaque16(question.TargetQID, id));

    /* Another server for it: it is asked anew. */
    only(ANY_LIST, (struct resolver){.servers = "127.0.0.4", .port = 9});
    CHECK(question.qDNSServer == mDNSStorage.DNSServers && question.qDNSServer != NULL);
    CHECK(!mDNSSameOpaque16(question.TargetQID, id));

    /* The core looks by itself when an interface changes, and finds the same. */
    group = question.qDNSServer->resGroupID;
    uDNS_SetupDNSConfig(&mDNSStorage);
    CHECK(question.qDNSServer->resGroupID == group); /* so its answers stay good */
    IS("any . 127.0.0.4:9 on 0 for 0: 30 s\n");
    use(NULL);
    IS("");
    CHECK(question.qDNSServer == NULL);
    CHECK(settings_take(&mDNSStorage, NULL) == NULL);
    mDNS_StopQuery(&mDNSStorage, &question);
}

/* Many changes leave no more behind than one. */
static void often(void)
{
    enum { TIMES = 10000 };
    size_t before = 0;

    for (int i = 0; i < TIMES; i++) {
        dns_config_t *config = two_servers(++generation, i % 2 == 0 ? "127.0.0.2" : "127.0.0.3");

        config_add(config, SCOPED_LIST,
                   (struct resolver){.servers = "192.0.2.3",
                                     .search = i % 3 == 0 ? "a.example" : "b.example c.example",
                                     .index = 1 + (uint32_t)i % 5});
        use(config);
        if (i % 500 == 0)
            loop_turn(0);
        if (i == 6)
            before = mallinfo2().uordblks;
    }
    use(two_servers(++generation, "127.0.0.2"));
    CHECK(mallinfo2().uordblks <= before + 4096);
    use(NULL);
    IS("");
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    if (!loop_open())
        return 1;
    machine_loopback();
    CHECK(mDNS_Init(&mDNSStorage, NULL, cache, CACHE, mDNS_Init_AdvertiseLocalAddresses,
                    mDNS_Init_NoInitCallback, mDNS_Init_NoInitCallbackContext) == mStatus_NoError);
    table();
    damaged();
    changes();
    often();
    mDNS_StartExit(&mDNSStorage);
    mDNS_FinalExit(&mDNSStorage);
    release_core(&mDNSStorage);
    loop_close();
    return finish("settings");
}
