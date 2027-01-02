/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * mDNSResponder's server for programs, over real sockets, with messages written by hand:
 * every request, each of them cut short and in pieces, several on one connection, and
 * programs that send nonsense, do not read, or die. The network behind it is that of
 * world.h.
 *
 * client_check seeds <folder> writes what fuzz_client.c starts from instead.
 */

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "check.h"
#include "client.h"
#include "dns.h"
#include "world.h"

enum { ADD = 2, MORE = 1, SHARED = 0x10, UNIQUE = 0x20 };
enum {
    BAD_PARAMETER = -65540,
    STALE = -65572,
    NO_SUCH_RECORD = -65554,
    BAD_REFERENCE = -65541,
    NAME_CONFLICT = -65548
};

static struct request request;
static struct answer answer;
static struct message reply;

static size_t open_files(void)
{
    DIR *directory = opendir("/proc/self/fd");
    size_t count = 0;

    if (directory == NULL)
        abort();
    while (readdir(directory) != NULL)
        count++;
    closedir(directory);
    return count;
}

/* A DNS server that knows one address for every name, and answers what was asked. */
static unsigned answer_all(uint8_t last)
{
    unsigned count = 0;
    struct sent *sent;

    while ((sent = world_sent()) != NULL) {
        char name[256];
        uint16_t type;
        if (!mDNSIPPortIsZero(sent->from_port) && dns_asks(sent->bytes, sent->size, name, &type)) {
            dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
            dns_question(&reply, name, type);
            if (type == A)
                dns_a(&reply, name, 300, last);
            else
                dns_soa(&reply, "example", 60, 60);
            world_receive(sent->to.ip.v4.b, 53, mDNSVal16(sent->from_port), false, reply.bytes,
                          reply.size);
            count++;
        }
        free(sent);
    }
    world_run(1);
    return count;
}

/* Sends the request on a connection of its own and takes its error. */
static int open_with(const struct request *what, int32_t expected)
{
    int fd = world_client();
    int32_t error = 1;

    CHECK(client_send(fd, what->bytes, what->size));
    world_run(0);
    CHECK(client_error(fd, &error) && error == expected);
    return fd;
}

/* Whether the server still does its work for a program that has just come. */
static bool alive(void)
{
    static unsigned number;
    char name[64];
    int32_t error = 1;
    bool good;
    int fd = world_client();

    world_forget();
    snprintf(name, sizeof(name), "alive%u.example.com", ++number);
    ask_record(&request, 0, 0, name, A);
    client_send(fd, request.bytes, request.size);
    world_run(0);
    good = client_error(fd, &error) && error == 0;
    answer_all(200);
    good = good && client_answer(fd, &answer) && answer.op == QUERY_REPLY && answer.error == 0;
    close(fd);
    world_run(0);
    return good;
}

/* ---- a name ---- */

static void query(void)
{
    static const char name[] = "www.example.com.";
    const uint64_t context = 0x1122334455667788;
    size_t at = sizeof(name);
    int fd, second;

    ask_record(&request, 0, context, "www.example.com", A);
    fd = open_with(&request, 0);
    CHECK(!client_answer(fd, &answer));
    CHECK(mDNSStorage.Questions != NULL && mDNSStorage.Questions->euid == 501);
    CHECK(answer_all(21) == 1);
    CHECK(client_answer(fd, &answer));
    CHECK(answer.op == QUERY_REPLY && answer.context == context);
    CHECK(answer.error == 0 && (answer.flags & (ADD | MORE)) == ADD && answer.interface == 0);
    CHECK(answer.size == at + 2 + 2 + 2 + 4 + 4);
    CHECK(memcmp(answer.bytes, name, at) == 0);
    CHECK(dns_get16(answer.bytes + at) == A && dns_get16(answer.bytes + at + 2) == IN);
    CHECK(dns_get16(answer.bytes + at + 4) == 4);
    CHECK(memcmp(answer.bytes + at + 6, "\xc6\x33\x64\x15", 4) == 0);
    CHECK(!client_answer(fd, &answer));

    /* Another program gets it at once, from the cache. */
    second = open_with(&request, 0);
    CHECK(client_answer(second, &answer) && answer.size == at + 14);
    CHECK(answer_all(22) == 0);
    close(second);

    ask_addresses(&request, 0, 5, "www.example.com");
    second = open_with(&request, 0);
    CHECK(client_answer(second, &answer) && answer.op == ADDRESS_REPLY && answer.context == 5);
    CHECK(memcmp(answer.bytes + at + 6, "\xc6\x33\x64\x15", 4) == 0);
    close(second);
    close(fd);
    world_run(0);

    /* Names that are none. */
    static const char *const bad[] = {
        "..",
        "a..b",
        ".a",
        "a.b.c..",
        "0123456789012345678901234567890123456789012345678901234567890123.example.com",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        ask_record(&request, 0, 0, bad[i], A);
        close(open_with(&request, BAD_PARAMETER));
        ask_addresses(&request, 0, 0, bad[i]);
        close(open_with(&request, BAD_PARAMETER));
    }
    CHECK(answer_all(1) == 0);
}

/* A name that does not exist. */
static void missing(void)
{
    struct sent *sent;
    int fd;

    ask_record(&request, 0, 0, "missing.example.com", A);
    request.bytes[HEADER + 2] = 0x10; /* kDNSServiceFlagsReturnIntermediates */
    fd = open_with(&request, 0);
    sent = world_sent();
    while (sent != NULL && mDNSIPPortIsZero(sent->from_port)) {
        free(sent);
        sent = world_sent();
    }
    CHECK(sent != NULL);
    if (sent != NULL) {
        dns_begin(&reply, dns_get16(sent->bytes), RESPONSE | NXDOMAIN);
        dns_question(&reply, "missing.example.com", A);
        dns_soa(&reply, "example.com", 60, 60);
        world_receive(sent->to.ip.v4.b, 53, mDNSVal16(sent->from_port), false, reply.bytes,
                      reply.size);
    }
    free(sent);
    world_run(0);
    CHECK(client_answer(fd, &answer) && answer.error == NO_SUCH_RECORD);
    close(fd);
}

/* ---- several on one connection ---- */

static int shared(void)
{
    request_begin(&request, CONNECTION, 0, 0, 0);
    return open_with(&request, 0);
}

/* As the library does it: with a socket for the error beside the empty path. */
static int32_t add(int fd, const struct request *what)
{
    static struct request whole;
    int pair[2];
    int32_t error = 1;

    whole.size = 0;
    put_bytes(&whole, what->bytes, HEADER);
    put_text(&whole, "");
    put_bytes(&whole, what->bytes + HEADER, what->size - HEADER);
    request_done(&whole);
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
        abort();
    CHECK(client_send(fd, whole.bytes, HEADER));
    CHECK(client_send_with(fd, whole.bytes + HEADER, whole.size - HEADER, &pair[1], 1));
    close(pair[1]);
    world_run(0);
    CHECK(client_error(pair[0], &error));
    CHECK(client_closed(pair[0]));
    close(pair[0]);
    return error;
}

static void several(void)
{
    const size_t files = open_files();
    unsigned seen = 0;
    int fd = shared();

    for (unsigned i = 0; i < 20; i++) {
        char name[32];
        snprintf(name, sizeof(name), "s%u.example.com", i);
        ask_record(&request, i % 2 == 0 ? 0 : NO_ERROR_SOCKET, 100 + i, name, A);
        if (i % 2 == 0)
            CHECK(add(fd, &request) == 0);
        else {
            CHECK(client_send(fd, request.bytes, request.size));
            world_run(0);
        }
    }
    /* Every third one is taken back before the answers come. */
    for (unsigned i = 0; i < 20; i += 3) {
        request_begin(&request, CANCEL, 0, 100 + i, 0);
        CHECK(client_send(fd, request.bytes, request.size));
    }
    world_run(0);
    answer_all(30);
    while (client_answer(fd, &answer)) {
        CHECK(answer.context >= 100 && answer.context < 120 && (answer.context - 100) % 3 != 0);
        seen |= 1U << (answer.context - 100);
    }
    CHECK(seen == 0x66db6db6 % (1U << 20));

    /* An error without a socket for it is a message. */
    ask_record(&request, NO_ERROR_SOCKET, 7, "a..b", A);
    CHECK(client_send(fd, request.bytes, request.size));
    world_run(0);
    CHECK(client_answer(fd, &answer) && answer.op == ERROR_REPLY && answer.context == 7);
    CHECK(answer.error == BAD_PARAMETER);
    ask_record(&request, 0, 8, "a..b", A);
    CHECK(add(fd, &request) == BAD_PARAMETER);

    /* A connection that was not made for several gets no second. */
    ask_record(&request, 0, 1, "one.example.com", A);
    int single = open_with(&request, 0);
    ask_record(&request, NO_ERROR_SOCKET, 2, "two.example.com", A);
    CHECK(client_send(single, request.bytes, request.size));
    world_run(0);
    CHECK(client_closed(single));
    close(single);
    close(fd);
    world_run(0);
    CHECK(mDNSStorage.Questions == NULL || mDNSStorage.Questions->euid == 0);
    CHECK(open_files() == files);
}

/* ---- services on the link ---- */

static size_t text_at(const struct answer *from, size_t place, const char *text)
{
    size_t size = strlen(text) + 1;

    if (place > from->size || size > from->size - place ||
        memcmp(from->bytes + place, text, size) != 0) {
        CHECK(!"the text is there");
        fprintf(stderr, "  not \"%s\" but \"%.*s\"\n", text, (int)(from->size - place),
                (const char *)from->bytes + place);
        return place;
    }
    return place + size;
}

static void service_in(const char *domain, uint16_t port)
{
    request_begin(&request, REGISTER_SERVICE, 0, 1, 0);
    put_number(&request, 0);
    put_number(&request, 0);
    put_text(&request, "Files");
    put_text(&request, "_test._tcp");
    put_text(&request, domain);
    put_text(&request, "");
    put_bytes(&request, (const uint8_t[]){(uint8_t)(port >> 8), (uint8_t)port}, 2);
    put_short(&request, 4);
    put_bytes(&request, "\3a=b", 4);
    request_done(&request);
}

static void service_request(uint16_t port)
{
    service_in("", port);
}

static void services(void)
{
    int server, browser, resolver, records;
    size_t at;

    request_begin(&request, BROWSE, 0, 2, 0);
    put_number(&request, 0);
    put_number(&request, 0);
    put_text(&request, "_test._tcp");
    put_text(&request, "");
    request_done(&request);
    browser = open_with(&request, 0);

    service_request(8080);
    server = open_with(&request, 0);
    world_run(3000); /* asks three times whether the name is free */
    CHECK(client_answer(server, &answer) && answer.op == SERVICE_REPLY && answer.error == 0);
    at = text_at(&answer, 0, "Files");
    at = text_at(&answer, at, "_test._tcp.");
    text_at(&answer, at, "local.");
    CHECK(client_answer(browser, &answer) && answer.op == BROWSE_REPLY && (answer.flags & ADD));
    at = text_at(&answer, 0, "Files");
    at = text_at(&answer, at, "_test._tcp.");
    text_at(&answer, at, "local.");

    request_begin(&request, RESOLVE, 0, 3, 0);
    put_number(&request, 0);
    put_number(&request, 0);
    put_text(&request, "Files");
    put_text(&request, "_test._tcp");
    put_text(&request, "local");
    request_done(&request);
    resolver = open_with(&request, 0);
    world_run(100);
    CHECK(client_answer(resolver, &answer) && answer.op == RESOLVE_REPLY && answer.error == 0);
    at = text_at(&answer, 0, "Files._test._tcp.local.");
    at = text_at(&answer, at, "test-machine.local.");
    CHECK(answer.size == at + 8 && dns_get16(answer.bytes + at) == 8080);
    CHECK(dns_get16(answer.bytes + at + 2) == 4 && memcmp(answer.bytes + at + 4, "\3a=b", 4) == 0);

    /* The text of the service changes. */
    request_begin(&request, UPDATE_RECORD, NO_ERROR_SOCKET, 1, 0xffffffff);
    put_number(&request, 0);
    put_short(&request, 4);
    put_bytes(&request, "\3a=c", 4);
    put_number(&request, 0);
    request_done(&request);
    CHECK(client_send(server, request.bytes, request.size));
    world_run(3000);
    CHECK(client_answer(resolver, &answer) && answer.op == RESOLVE_REPLY);
    CHECK(answer.size >= 4 && memcmp(answer.bytes + answer.size - 4, "\3a=c", 4) == 0);

    world_describe();

    /* One more record for it, and away with it. */
    request_begin(&request, ADD_RECORD, NO_ERROR_SOCKET, 1, 9);
    put_number(&request, 0);
    put_short(&request, 0x1234);
    put_short(&request, 3);
    put_bytes(&request, "xyz", 3);
    put_number(&request, 0);
    request_done(&request);
    CHECK(client_send(server, request.bytes, request.size));
    world_run(1000);
    ask_record(&request, 0, 4, "Files._test._tcp.local", 0x1234);
    int query = open_with(&request, 0);
    world_run(1000);
    CHECK(client_answer(query, &answer) && answer.error == 0);
    request_begin(&request, REMOVE_RECORD, NO_ERROR_SOCKET, 1, 9);
    put_number(&request, 0);
    request_done(&request);
    CHECK(client_send(server, request.bytes, request.size));
    world_run(3000);
    CHECK(client_answer(query, &answer) && (answer.flags & ADD) == 0);
    close(query);

    /* A record of its own, on a connection for several. */
    records = shared();
    request_begin(&request, REGISTER_RECORD, 0, 5, 1);
    put_number(&request, UNIQUE);
    put_number(&request, WORLD_INTERFACE);
    put_text(&request, "host9.local");
    put_short(&request, A);
    put_short(&request, IN);
    put_short(&request, 4);
    put_bytes(&request, "\xc6\x33\x64\x09", 4);
    put_number(&request, 120);
    request_done(&request);
    CHECK(add(records, &request) == 0);
    world_run(3000);
    CHECK(client_answer(records, &answer) && answer.op == RECORD_REPLY && answer.error == 0);
    ask_addresses(&request, 0, 6, "host9.local");
    query = open_with(&request, 0);
    world_run(1000);
    CHECK(client_answer(query, &answer) && answer.error == 0 && (answer.flags & ADD));
    close(query);
    request_begin(&request, REMOVE_RECORD, 0, 5, 1);
    put_number(&request, 0);
    request_done(&request);
    CHECK(add(records, &request) == 0);
    request_begin(&request, REMOVE_RECORD, 0, 5, 77);
    put_number(&request, 0);
    request_done(&request);
    CHECK(add(records, &request) == BAD_REFERENCE);
    close(records);

    /* The program that offers it ends: the browser is told. */
    close(server);
    world_run(5000);
    CHECK(client_answer(browser, &answer) && answer.op == BROWSE_REPLY && !(answer.flags & ADD));
    text_at(&answer, 0, "Files");
    close(browser);
    close(resolver);
}

/* ---- records that say how old they are ---- */

static int32_t aged(int fd, uint32_t number, uint32_t age, uint32_t key)
{
    request_begin(&request, REGISTER_RECORD, MORE_VALUES, number, number);
    put_number(&request, UNIQUE);
    put_number(&request, WORLD_INTERFACE);
    put_text(&request, "aged.local");
    put_short(&request, A);
    put_short(&request, IN);
    put_short(&request, 4);
    put_bytes(&request, "\xc6\x33\x64\x0a", 4);
    put_number(&request, 120);
    put_value(&request, RECORD_TIME, age);
    put_value(&request, HOST_KEY, key);
    request_done(&request);
    return add(fd, &request);
}

static void ages(void)
{
    enum { WEEK = 7 * 86400 };
    int fd = shared();

    CHECK(aged(fd, 1, WEEK + 1, 7) == BAD_PARAMETER);
    CHECK(aged(fd, 1, UINT32_MAX, 7) == BAD_PARAMETER);
    CHECK(aged(fd, 2, 100, 7) == 0);
    /* One that is older, of the same host, comes too late; a younger one takes its place. */
    CHECK(aged(fd, 3, 5000, 7) == STALE);
    CHECK(aged(fd, 3, 10, 7) == 0);
    close(fd);
}

/* Another age for the record of a number, and its host. */
static int32_t age_again(int fd, uint32_t number, uint32_t age, uint32_t key)
{
    request_begin(&request, UPDATE_RECORD, MORE_VALUES, number, number);
    put_number(&request, 0);
    put_short(&request, 0);
    put_number(&request, 0);
    put_value(&request, RECORD_TIME, age);
    put_value(&request, HOST_KEY, key);
    request_done(&request);
    return add(fd, &request);
}

static void ages_change(void)
{
    enum { WEEK = 7 * 86400, NO_REFERENCE = -65541 };
    int fd = shared();

    CHECK(aged(fd, 1, 100, 7) == 0);
    CHECK(age_again(fd, 1, WEEK + 1, 7) == BAD_PARAMETER);
    CHECK(age_again(fd, 1, 5000, 7) == 0); /* an older one changes nothing */
    CHECK(aged(fd, 2, 200, 7) == STALE);
    CHECK(age_again(fd, 1, 10, 7) == 0);
    CHECK(aged(fd, 2, 50, 7) == STALE);
    CHECK(age_again(fd, 9, 10, 7) == NO_REFERENCE);
    close(fd);
}

/* ---- records that a DNS server has, which take updates (RFC 2136) ---- */

static void zone_request(uint32_t flags, const char *name)
{
    request_begin(&request, REGISTER_RECORD, 0, 1, 1);
    put_number(&request, flags);
    put_number(&request, 0);
    put_text(&request, name);
    put_short(&request, A);
    put_short(&request, IN);
    put_short(&request, 4);
    put_bytes(&request, "\xc6\x33\x64\x0c", 4);
    put_number(&request, 120);
    request_done(&request);
}

static void zone_change(uint8_t last)
{
    const uint8_t address[4] = {198, 51, 100, last};

    request_begin(&request, UPDATE_RECORD, 0, 1, 1);
    put_number(&request, 0);
    put_short(&request, 4);
    put_bytes(&request, address, 4);
    put_number(&request, 120);
    request_done(&request);
}

/* The server answers for some seconds, updates with a code. How many there were. */
static unsigned zone_serve(uint8_t code, int seconds)
{
    static struct message message;
    unsigned updates = 0;
    struct sent *sent;

    for (int i = 0; i < seconds * 2; i++) {
        while ((sent = world_sent()) != NULL) {
            if (sent->interface == NULL && sent->to.type == mDNSAddrType_IPv4 &&
                dns_serve_zone(&message, sent->bytes, sent->size, code)) {
                updates += (message.bytes[2] >> 3 & 15) == UPDATE;
                world_answer(sent, message.bytes, message.size);
            }
            free(sent);
        }
        world_run(500);
    }
    return updates;
}

static void zone(void)
{
    enum { REFUSED = 5, FORM_ERROR = 1 };
    int records = shared();

    zone_request(SHARED, "printer.example.com");
    CHECK(add(records, &request) == 0);
    CHECK(zone_serve(0, 10) == 1);
    CHECK(client_answer(records, &answer) && answer.op == RECORD_REPLY && answer.error == 0);
    for (uint8_t last = 20; last < 23; last++) {
        zone_change(last);
        CHECK(add(records, &request) == 0);
    }
    CHECK(zone_serve(0, 20) >= 2);
    world_describe();
    close(records);
    CHECK(zone_serve(0, 10) == 1); /* it is taken back */

    /* A server that does not want it is asked again, later and later. */
    records = shared();
    zone_request(SHARED, "printer.example.com");
    CHECK(add(records, &request) == 0);
    const unsigned refused = zone_serve(REFUSED, 60);
    CHECK(refused >= 2 && refused < 20);
    CHECK(zone_serve(FORM_ERROR, 4000) >= 1);
    close(records);
    zone_serve(0, 10);
}

/* A service in the domain of a server. The server has it only once it says a name for the
   address of this machine, which is the target. */
static void service_of_zone(void)
{
    static const char *const search[] = {"example.com"};
    static const struct settings settings = {.search = search, .search_count = 1};
    int service;

    service_in("example.com", 8080);
    service = open_with(&request, 0);
    world_run(1000);
    world_change(&settings);
    world_run(1000);
    CHECK(!client_answer(service, &answer));
    CHECK(zone_serve(0, 60) >= 1);
    CHECK(client_answer(service, &answer) && answer.op == SERVICE_REPLY && answer.error == 0);
    text_at(&answer, text_at(&answer, text_at(&answer, 0, "Files"), "_test._tcp."), "example.com.");
    world_describe();

    /* Nobody says the name of this machine any more, and the service has no target. */
    world_run(600000);
    close(service);
    CHECK(zone_serve(0, 60) >= 1);
}

/* The router gives no port, so the service has no target that the server could say. Then
   the machine has another name, and it all starts again. */
static void service_without_router(void)
{
    int service;

    service_in("example.com", 8080);
    service = open_with(&request, 0);
    zone_serve(BEHIND_ROUTER, 60);
    CHECK(!client_answer(service, &answer));
    world_run(600000);
    zone_serve(BEHIND_ROUTER, 600);
    CHECK(!client_answer(service, &answer));
    close(service);
    zone_serve(BEHIND_ROUTER, 60);
}

/* What the link hears of a name says nothing of the record that the server has. */
static void not_on_the_link(void)
{
    static const uint8_t neighbour[4] = {10, 1, 2, 77};
    static struct message said;
    int server = shared();

    zone_request(UNIQUE, "printer.example.com");
    CHECK(add(server, &request) == 0);
    CHECK(zone_serve(0, 10) == 1);
    CHECK(client_answer(server, &answer) && answer.op == RECORD_REPLY && answer.error == 0);
    world_forget();
    /* The same address says goodbye there, and then the name has another one. */
    for (uint32_t ttl = 0; ttl <= 120; ttl += 120) {
        dns_begin(&said, 0, AUTHORITATIVE);
        dns_a(&said, "printer.example.com", ttl, ttl == 0 ? 12 : 99);
        world_receive(neighbour, 5353, 5353, true, said.bytes, said.size);
        world_run(5000);
        for (struct sent *sent; (sent = world_sent()) != NULL; free(sent))
            CHECK(sent->interface == NULL);
    }
    CHECK(!client_answer(server, &answer)); /* and so there is no conflict */
    close(server);
}

/* A record for a DNS server that changes twice before the server has it, and then goes. */
static void early_change(void)
{
    int records = shared();

    zone_request(SHARED, "early.example.com");
    CHECK(add(records, &request) == 0);
    for (uint8_t last = 13; last < 15; last++) {
        zone_change(last);
        CHECK(add(records, &request) == 0);
    }
    close(records); /* what stays is for the leak check of the sanitizer */
}

/* A record on the link, changed right away. */
static int changed_record(uint32_t kind)
{
    int records = shared();

    request_begin(&request, REGISTER_RECORD, 0, 1, 1);
    put_number(&request, kind);
    put_number(&request, 0);
    put_text(&request, "lamp.local");
    put_short(&request, A);
    put_short(&request, IN);
    put_short(&request, 4);
    put_bytes(&request, "\xc6\x33\x64\x0f", 4);
    put_number(&request, 120);
    request_done(&request);
    CHECK(add(records, &request) == 0);
    world_run(3000);
    CHECK(client_answer(records, &answer) && answer.op == RECORD_REPLY && answer.error == 0);
    request_begin(&request, UPDATE_RECORD, 0, 1, 1);
    put_number(&request, 0);
    put_short(&request, 4);
    put_bytes(&request, "\xc6\x33\x64\x10", 4);
    put_number(&request, 120);
    request_done(&request);
    CHECK(add(records, &request) == 0);
    return records;
}

/* The program ends while its update still waits to be announced. */
static void gone_in_change(void)
{
    close(changed_record(SHARED));
    world_run(5000);
}

/* Another machine has the name: the program hears that, and what it had is freed. */
static void lost_after_change(void)
{
    static const uint8_t neighbour[4] = {10, 1, 2, 77};
    static struct message claim;
    int records = changed_record(UNIQUE);

    world_run(5000);
    for (int i = 0; i < 20; i++) {
        dns_begin(&claim, 0, AUTHORITATIVE);
        const size_t place = dns_record(&claim, ANSWER, "lamp.local", A, IN | FLUSH, 120);
        dns_put(&claim, neighbour, 4);
        dns_end(&claim, place);
        world_receive(neighbour, 5353, 5353, true, claim.bytes, claim.size);
        world_run(200);
    }
    CHECK(client_answer(records, &answer) && answer.error == NAME_CONFLICT);
    close(records);
}

/* A service without a port says that there is none with its name. This one has an age too. */
static int no_such_service(const char *name, uint32_t flags, uint32_t age)
{
    request_begin(&request, REGISTER_SERVICE, MORE_VALUES, 1, 0);
    put_number(&request, flags);
    put_number(&request, 0);
    put_text(&request, name);
    put_text(&request, "_test._tcp");
    put_text(&request, "");
    put_text(&request, "");
    put_short(&request, 0);
    put_short(&request, 0);
    put_value(&request, RECORD_TIME, age);
    put_value(&request, HOST_KEY, 7);
    request_done(&request);
    return open_with(&request, 0);
}

static void without_port(void)
{
    enum { NO_NEW_NAME = 8 };
    static const uint8_t neighbour[4] = {10, 1, 2, 77};
    static struct message claim;

    close(no_such_service("First", 0, 1)); /* before and after it was announced */
    world_run(0);
    int server = no_such_service("Second", 0, 1);
    world_run(5000);
    CHECK(client_answer(server, &answer) && answer.error == 0);
    close(server);
    world_run(1000);

    /* A younger one of the same host takes the place of an older one. */
    int older = no_such_service("Fifth", 0, 500);
    world_run(5000);
    CHECK(client_answer(older, &answer) && answer.error == 0);
    server = no_such_service("Fifth", 0, 5);
    world_run(5000);
    CHECK(client_answer(server, &answer) && answer.error == 0);
    CHECK(client_answer(older, &answer) && answer.error == STALE);
    close(older);
    close(server);
    world_run(1000);

    /* Another machine has the name: a new one is taken, or the program hears of it. */
    for (uint32_t flags = 0; flags <= NO_NEW_NAME; flags += NO_NEW_NAME) {
        server = no_such_service(flags == 0 ? "Third" : "Fourth", flags, 1);
        world_run(3000);
        CHECK(client_answer(server, &answer) && answer.error == 0);
        for (int i = 0; i < 10; i++) {
            dns_begin(&claim, 0, AUTHORITATIVE);
            const size_t place = dns_record(
                &claim, ANSWER, flags == 0 ? "Third._test._tcp.local" : "Fourth._test._tcp.local",
                SRV, IN | FLUSH, 120);
            dns_put(&claim, "\0\0\0\0\0\x50", 6);
            dns_name(&claim, "other.local");
            dns_end(&claim, place);
            world_receive(neighbour, 5353, 5353, true, claim.bytes, claim.size);
            world_run(200);
        }
        world_run(3000);
        if (flags == NO_NEW_NAME)
            CHECK(client_answer(server, &answer) && answer.error == NAME_CONFLICT);
        else {
            CHECK(client_answer(server, &answer) && (answer.flags & ADD) == 0);
            CHECK(client_answer(server, &answer) && answer.error == 0);
            text_at(&answer, 0, "Third (2)");
        }
        close(server);
        world_run(1000);
    }
}

/* ---- the other requests ---- */

/* Interfaces that this machine does not have: the request is refused (ADR-1174). */
static void no_such_interface(void)
{
    enum { BETWEEN_MACHINES = -3, LOW_ENERGY = -4 };

    for (int index = LOW_ENERGY; index <= BETWEEN_MACHINES; index++) {
        int records = shared();

        request_begin(&request, REGISTER_RECORD, 0, 1, 1);
        put_number(&request, SHARED);
        put_number(&request, (uint32_t)index);
        put_text(&request, "left.example.com");
        put_short(&request, A);
        put_short(&request, IN);
        put_short(&request, 4);
        put_bytes(&request, "\xc6\x33\x64\x0b", 4);
        put_number(&request, 120);
        request_done(&request);
        CHECK(add(records, &request) == BAD_PARAMETER);
        close(records);

        request_begin(&request, BROWSE, 0, 1, 0);
        put_number(&request, 0);
        put_number(&request, (uint32_t)index);
        put_text(&request, "_x._tcp");
        put_text(&request, "");
        request_done(&request);
        close(open_with(&request, BAD_PARAMETER));
    }
}

static void others(void)
{
    uint8_t bytes[16];
    int fd;

    /* The version: an error, a size and the number. */
    request_begin(&request, GET_PROPERTY, 0, 0, 0);
    put_text(&request, "DaemonVersion");
    request_done(&request);
    fd = world_client();
    client_send(fd, request.bytes, request.size);
    world_run(0);
    CHECK(recv(fd, bytes, sizeof(bytes), MSG_DONTWAIT) == 12);
    CHECK(memcmp(bytes, "\0\0\0\0\0\0\0\4", 8) == 0);
    CHECK((uint32_t)(dns_get16(bytes + 8) << 16 | dns_get16(bytes + 10)) == _DNS_SD_H);
    close(fd);
    request_begin(&request, GET_PROPERTY, 0, 0, 0);
    put_text(&request, "Other");
    request_done(&request);
    close(open_with(&request, BAD_PARAMETER));

    for (uint32_t flags = 0x40; flags <= 0x80; flags += 0x40) {
        request_begin(&request, ENUMERATE, 0, 0, 0);
        put_number(&request, flags);
        put_number(&request, 0);
        request_done(&request);
        fd = open_with(&request, 0);
        world_run(100);
        CHECK(client_answer(fd, &answer) && answer.op == 64);
        text_at(&answer, 0, "local.");
        close(fd);
    }
    request_begin(&request, SET_DOMAIN, 0, 0, 0);
    put_number(&request, ADD);
    put_text(&request, "example.com");
    request_done(&request);
    close(open_with(&request, 0));
    request.bytes[HEADER + 3] = 0;
    close(open_with(&request, 0));

    request_begin(&request, RECONFIRM, 0, 0, 0);
    put_number(&request, 0);
    put_number(&request, WORLD_INTERFACE);
    put_text(&request, "gone.local");
    put_short(&request, A);
    put_short(&request, IN);
    put_short(&request, 4);
    put_bytes(&request, "\1\2\3\4", 4);
    request_done(&request);
    fd = world_client();
    client_send(fd, request.bytes, request.size);
    world_run(100);
    close(fd);

    /* This machine is behind no router that maps ports: the program hears nothing bad. */
    request_begin(&request, MAP_PORT, 0, 0, 0);
    put_number(&request, 0);
    put_number(&request, 0);
    put_number(&request, 0x10);
    put_bytes(&request, "\0\120\0\120", 4);
    put_number(&request, 3600);
    request_done(&request);
    fd = open_with(&request, 0);
    world_run(60 * 1000);
    close(fd);

    /* Who another program is: its number before everything else. */
    request_begin(&request, DELEGATE, 0, 0, 0);
    put_number(&request, 1234);
    request_done(&request);
    fd = open_with(&request, 0);
    ask_record(&request, NO_ERROR_SOCKET, 1, "delegate.example.com", A);
    client_send(fd, request.bytes, request.size);
    world_run(0);
    CHECK(answer_all(3) == 1 && client_answer(fd, &answer));
    close(fd);
    world_run(0);
}

/* ---- damaged requests ---- */

/* One good message for each request that there is. */
static void example(uint32_t op)
{
    request_begin(&request, op, NO_ERROR_SOCKET, 1, 1);
    switch (op) {
    case CONNECTION:
    case CANCEL:
        break;
    case DELEGATE:
        put_number(&request, 1);
        break;
    case REGISTER_RECORD:
    case RECONFIRM:
        put_number(&request, UNIQUE);
        put_number(&request, 0);
        put_text(&request, "r.local");
        put_short(&request, TXT);
        put_short(&request, IN);
        put_short(&request, 4);
        put_bytes(&request, "\3x=y", 4);
        if (op == REGISTER_RECORD)
            put_number(&request, 60);
        break;
    case REMOVE_RECORD:
        put_number(&request, 0);
        break;
    case ENUMERATE:
        put_number(&request, 0x40);
        put_number(&request, 0);
        break;
    case REGISTER_SERVICE:
        service_request(99);
        return;
    case BROWSE:
        put_number(&request, 0);
        put_number(&request, 0);
        put_text(&request, "_a._udp");
        put_text(&request, "local");
        break;
    case RESOLVE:
        put_number(&request, 0);
        put_number(&request, 0);
        put_text(&request, "I");
        put_text(&request, "_a._udp");
        put_text(&request, "local");
        break;
    case QUERY:
        ask_record(&request, NO_ERROR_SOCKET, 1, "q.example.com", TXT);
        return;
    case ADD_RECORD:
        put_number(&request, 0);
        put_short(&request, TXT);
        put_short(&request, 2);
        put_bytes(&request, "\1z", 2);
        put_number(&request, 60);
        break;
    case UPDATE_RECORD:
        put_number(&request, 0);
        put_short(&request, 2);
        put_bytes(&request, "\1z", 2);
        put_number(&request, 60);
        break;
    case SET_DOMAIN:
        put_number(&request, 0);
        put_text(&request, "example.com");
        break;
    case GET_PROPERTY:
        put_text(&request, "DaemonVersion");
        break;
    case MAP_PORT:
        put_number(&request, 0);
        put_number(&request, 0);
        put_number(&request, 0x10);
        put_number(&request, 0x00500050);
        put_number(&request, 60);
        break;
    case ADDRESSES:
        ask_addresses(&request, NO_ERROR_SOCKET, 1, "q.example.com");
        return;
    default:
        put_bytes(&request, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 21);
        break;
    }
    request_done(&request);
}

/* Cut at every byte, both with a size that fits and with the one of the whole. */
static void cut(void)
{
    static struct request whole;
    const size_t files = open_files();

    for (uint32_t op = 0; op < 70; op++)
        for (int on_shared = 0; on_shared < 2; on_shared++) {
            example(op);
            whole = request;
            for (size_t size = 0; size <= whole.size; size++) {
                int fd = on_shared ? shared() : world_client();
                request = whole;
                request.size = size;
                if (size >= HEADER && size % 2 == 0)
                    request_done(&request);
                CHECK(size == 0 || client_send(fd, request.bytes, size));
                world_run(0);
                close(fd);
                world_run(0);
            }
        }
    CHECK(open_files() == files);
    CHECK(alive());
}

/* In pieces of one byte it is the same request. */
static void pieces(void)
{
    int32_t error = 1;
    int fd = world_client();

    ask_record(&request, 0, 0, "pieces.example.com", A);
    for (size_t i = 0; i < request.size; i++) {
        CHECK(!client_error(fd, &error));
        CHECK(client_send(fd, request.bytes + i, 1));
        world_run(0);
    }
    CHECK(client_error(fd, &error) && error == 0);
    CHECK(answer_all(9) == 1 && client_answer(fd, &answer));
    close(fd);
}

/* Every byte of every request with each of its bits changed. */
static void changed(void)
{
    static struct request whole;
    const size_t files = open_files();

    for (uint32_t op = 1; op < 20; op++) {
        example(op);
        whole = request;
        for (size_t bit = 0; bit < whole.size * 8; bit++) {
            int fd = op == REGISTER_RECORD || bit % 2 == 0 ? shared() : world_client();
            request = whole;
            request.bytes[bit / 8] ^= (uint8_t)(1 << bit % 8);
            client_send(fd, request.bytes, request.size);
            world_run(0);
            close(fd);
            world_run(0);
        }
        world_forget();
    }
    CHECK(open_files() == files);
    CHECK(alive());
}

static void nonsense(void)
{
    static const uint32_t versions[] = {0, 2, 0x01000000, 0xffffffff};
    static const uint32_t sizes[] = {70001, 0x7fffffff, 0x80000000, 0xffffffff, 0xffffffe4};

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {
        int fd = world_client();
        example(QUERY);
        size_t size = request.size;
        request.size = 0;
        put_number(&request, versions[i]);
        client_send(fd, request.bytes, size);
        world_run(0);
        CHECK(client_closed(fd));
        close(fd);
    }
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        int fd = world_client();
        example(QUERY);
        request.size = 4;
        put_number(&request, sizes[i]);
        client_send(fd, request.bytes, HEADER);
        world_run(0);
        CHECK(client_closed(fd));
        close(fd);
    }
    CHECK(alive());
}

/* ---- programs that misbehave ---- */

/* Descriptors that no request needs are not kept. */
static void carried(void)
{
    const size_t files = open_files();
    int pipes[2], list[16];
    int fd = shared();

    if (pipe(pipes) != 0)
        abort();
    for (int i = 0; i < 16; i++)
        list[i] = pipes[i % 2];
    for (size_t count = 1; count <= 16; count++) {
        ask_record(&request, NO_ERROR_SOCKET, count, "carried.example.com", A);
        CHECK(client_send(fd, request.bytes, HEADER));
        CHECK(client_send_with(fd, request.bytes + HEADER, request.size - HEADER, list, count));
        world_run(0);
        int alone = world_client();
        ask_record(&request, 0, count, "carried.example.com", A);
        CHECK(client_send(alone, request.bytes, HEADER));
        CHECK(client_send_with(alone, request.bytes + HEADER, request.size - HEADER, list, count));
        world_run(0);
        close(alone);
        world_run(0);
    }
    /* A descriptor, and beside it the path of older libraries. */
    request_begin(&request, QUERY, 0, 1, 0);
    put_text(&request, "/nowhere");
    put_bytes(&request, "\0\0\0\0\0\0\0\0a.example.com\0\0\1\0\1", 26);
    request_done(&request);
    CHECK(client_send(fd, request.bytes, HEADER));
    CHECK(client_send_with(fd, request.bytes + HEADER, request.size - HEADER, list, 1));
    world_run(0);
    CHECK(client_closed(fd));
    close(pipes[0]);
    close(pipes[1]);
    close(fd);
    world_run(0);
    CHECK(open_files() == files);
}

/* The socket for the error is full, and nobody reads it: the server does not wait. */
static void full(void)
{
    const size_t files = open_files();
    char bytes[4096] = {0};
    int pair[2];
    int fd = world_client();

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
        abort();
    while (send(pair[1], bytes, sizeof(bytes), MSG_DONTWAIT) > 0)
        ;
    while (send(pair[1], bytes, 1, MSG_DONTWAIT) > 0)
        ;
    ask_record(&request, 0, 0, "full.example.com", A);
    CHECK(client_send(fd, request.bytes, HEADER));
    CHECK(client_send_with(fd, request.bytes + HEADER, request.size - HEADER, &pair[1], 1));
    close(pair[1]);
    alarm(20); /* it would be there for ever */
    world_run(0);
    alarm(0);
    CHECK(answer_all(4) == 1 && client_answer(fd, &answer));
    close(pair[0]);
    close(fd);
    world_run(0);
    CHECK(open_files() == files);
}

/* It asks for much and reads nothing: the others are served, and it ends one day. */
static void deaf(void)
{
    const size_t watched = world_watched;
    struct sent *sent;
    int fd = shared();

    for (unsigned i = 0; i < 200; i++) {
        ask_record(&request, NO_ERROR_SOCKET, i, "many.example.com", A);
        CHECK(client_send(fd, request.bytes, request.size));
        world_run(0);
        while (i == 0 && (sent = world_sent()) != NULL) {
            if (!mDNSIPPortIsZero(sent->from_port)) {
                dns_begin(&reply, dns_get16(sent->bytes), RESPONSE);
                dns_question(&reply, "many.example.com", A);
                for (uint8_t last = 0; last < 200; last++)
                    dns_a(&reply, "many.example.com", 86400, last);
                world_receive(sent->to.ip.v4.b, 53, mDNSVal16(sent->from_port), false, reply.bytes,
                              reply.size);
            }
            free(sent);
        }
    }
    CHECK(alive());
    /* After ten seconds it is counted, and after the sixtieth count it is over. */
    for (int minute = 0; minute < 8 * 60 && world_watched > watched; minute++)
        world_run(60 * 1000);
    CHECK(world_watched == watched);
    CHECK(alive());
    close(fd);
}

/* Programs that end at every moment of a request. */
static void dead(void)
{
    const size_t files = open_files(), watched = world_watched;

    for (uint32_t op = 1; op < 20; op++)
        for (int moment = 0; moment < 3; moment++) {
            int fd = op == REGISTER_RECORD || op == CANCEL ? shared() : world_client();
            example(op);
            client_send(fd, request.bytes, request.size);
            if (moment > 0)
                world_run(moment == 1 ? 0 : 400);
            close(fd);
        }
    world_run(1000);
    CHECK(open_files() == files && world_watched == watched);
    CHECK(alive());
}

/* Who is calling comes from the platform, and it may turn a program away. */
static void who(void)
{
    const size_t files = open_files();
    int fd;

    world_refuses = true;
    fd = world_client();
    world_run(0);
    CHECK(client_closed(fd));
    close(fd);
    world_refuses = false;
    CHECK(open_files() == files);

    world_uid = 777;
    ask_record(&request, 0, 0, "who.example.com", A);
    fd = open_with(&request, 0);
    CHECK(mDNSStorage.Questions != NULL && mDNSStorage.Questions->euid == 777);
    world_uid = 501;
    close(fd);
    world_run(0);
}

/* ---- */

static void nothing(void)
{
    world_run(1000);
}

static void cycle(void (*test)(void), mDNSs32 clock)
{
    size_t files = open_files();

    world_open(NULL, clock);
    test();
    world_run(0);
    CHECK(world_watched == 1); /* only the socket that programs connect to */
    world_close();
    CHECK(world_blocks == 0);
    CHECK(world_sockets == 0);
    CHECK(world_watched == 0);
    CHECK(open_files() == files);
}

/* ---- what the fuzzer starts from: each request, alone and on a shared connection ---- */

static void put(FILE *file, const void *bytes, size_t size)
{
    if (fwrite(bytes, 1, size, file) != size) {
        perror("seeds");
        exit(1);
    }
}

static FILE *seed(const char *folder, const char *name)
{
    char path[4096];
    FILE *file;

    snprintf(path, sizeof(path), "%s/%s", folder, name);
    file = fopen(path, "wb");
    if (file == NULL) {
        perror(path);
        exit(1);
    }
    return file;
}

/* The request as a step of fuzz_client.c, on its first connection. */
static void put_request(FILE *file, uint8_t op, uint8_t flags)
{
    const size_t size = request.size - HEADER;
    const uint8_t head[] = {0, op, flags, 0x11, (uint8_t)(size >> 8), (uint8_t)size};

    put(file, head, sizeof(head));
    put(file, request.bytes + HEADER, size);
}

static void seeds(const char *folder)
{
    static const uint8_t connection[] = {0, CONNECTION, 0, 0, 0, 0};
    static const uint8_t back[] = {5, 200, 6, 0, 5, 200, 7};
    static const uint8_t serve[] = {5, 240, 5, 100, 5, 240, 5, 100, 5, 240, 5, 100, 5, 130};
    static const uint8_t end[] = {5, 235, 5, 236, 4, 5, 240};
    char name[64];
    FILE *file;

    for (uint32_t op = 1; op < 20; op++)
        for (int on_shared = 0; on_shared < 2; on_shared++) {
            snprintf(name, sizeof(name), "request-%u-%d", op, on_shared);
            file = seed(folder, name);
            example(op);
            if (on_shared) {
                for (uint16_t type = 1; type <= 11; type++)
                    put_value(&request, type, 1);
                put(file, connection, sizeof(connection));
            }
            put_request(file, (uint8_t)op, NO_ERROR_SOCKET | (on_shared ? MORE_VALUES : 0));
            put(file, back, sizeof(back));
            fclose(file);
        }

    /* A record that a server has, changed and taken back; without and with an age. */
    for (uint8_t more = 0; more <= MORE_VALUES; more += MORE_VALUES) {
        file = seed(folder, more == 0 ? "zone" : "zone-aged");
        put(file, connection, sizeof(connection));
        for (uint8_t op = REGISTER_RECORD; op <= UPDATE_RECORD;
             op += UPDATE_RECORD - REGISTER_RECORD) {
            if (op == REGISTER_RECORD)
                zone_request(UNIQUE, more == 0 ? "a.example.com" : "a.local");
            else
                zone_change(1);
            if (more != 0) {
                put_value(&request, RECORD_TIME, op == REGISTER_RECORD ? 9 : 1);
                put_value(&request, HOST_KEY, 1);
            }
            put_request(file, op, more);
            put(file, serve, sizeof(serve));
        }
        put(file, end, sizeof(end));
        fclose(file);
    }

    /* And a service. */
    file = seed(folder, "zone-service");
    service_in("example.com", 80);
    put_request(file, REGISTER_SERVICE, 0);
    for (int i = 0; i < 3; i++)
        put(file, serve, sizeof(serve));
    put(file, end, sizeof(end));
    fclose(file);
}

int main(int count, char **words)
{
    const mDNSs32 clocks[] = {1000, 0x7fffffff - 2000};

    if (count == 3) {
        seeds(words[2]);
        return 0;
    }
    cycle(nothing, clocks[0]);
    for (int i = 0; i < 2; i++) {
        cycle(query, clocks[i]);
        cycle(missing, clocks[i]);
        cycle(several, clocks[i]);
        cycle(services, clocks[i]);
        cycle(ages, clocks[i]);
        cycle(ages_change, clocks[i]);
        cycle(zone, clocks[i]);
        cycle(service_of_zone, clocks[i]);
        cycle(service_without_router, clocks[i]);
        cycle(not_on_the_link, clocks[i]);
        cycle(early_change, clocks[i]);
        cycle(gone_in_change, clocks[i]);
        cycle(lost_after_change, clocks[i]);
        cycle(without_port, clocks[i]);
        cycle(no_such_interface, clocks[i]);
        cycle(others, clocks[i]);
        cycle(deaf, clocks[i]);
        cycle(dead, clocks[i]);
    }
    cycle(pieces, clocks[0]);
    cycle(nonsense, clocks[0]);
    cycle(who, clocks[0]);
    cycle(carried, clocks[0]);
    cycle(full, clocks[0]);
    cycle(cut, clocks[0]);
    cycle(changed, clocks[0]);
    return finish("client");
}
