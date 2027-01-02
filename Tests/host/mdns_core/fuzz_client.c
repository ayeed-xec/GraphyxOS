/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Messages of programs for mDNSResponder's server, over real sockets: requests with a
 * header that fits and bytes of any kind, several connections, pieces, descriptors, ends
 * at any time, and a network that answers now and then.
 */

#include <sys/socket.h>
#include <unistd.h>

#include "client.h"
#include "dns.h"
#include "fuzz.h"

static int clients[6];

static void drop(size_t which)
{
    if (clients[which] >= 0)
        close(clients[which]);
    clients[which] = -1;
}

static void request(int fd, struct input *input)
{
    static struct request message;
    uint8_t op = next(input), flags = next(input), context = next(input);
    struct input body = block(input);
    int carried[8];

    request_begin(&message, op, flags & 7, context & 15, context >> 4);
    if (body.size > sizeof(message.bytes) - HEADER)
        return;
    put_bytes(&message, body.bytes, body.size);
    request_done(&message);
    if ((flags & 0x80) == 0) {
        client_send(fd, message.bytes, message.size);
        return;
    }
    for (size_t i = 0; i < 8; i++)
        carried[i] = i % 2 == 0 ? STDERR_FILENO : fd;
    client_send(fd, message.bytes, HEADER);
    if (body.size > 0)
        client_send_with(fd, message.bytes + HEADER, body.size, carried, 1 + (flags >> 4 & 7));
}

/* Other servers and search domains. */
static void change(uint8_t what)
{
    static const struct server servers[] = {{NULL, {10, 1, 2, 54}}, {"local", {10, 1, 2, 53}}};
    static const char *const search[] = {"example.com", "b.local"};
    const struct settings settings = {.servers = servers,
                                      .server_count = what & 1 ? 2 : 1,
                                      .search = search,
                                      .search_count = what == 3 ? 0 : 2,
                                      .no_server = (what & 2) != 0};

    world_change(&settings);
    udsserver_handle_configchange(&mDNSStorage);
}

/* A DNS server that takes updates, and ends each with a code. */
static void serve_zone(uint8_t code)
{
    static struct message message;
    struct sent *sent;

    while ((sent = world_sent()) != NULL) {
        if (sent->interface == NULL && sent->to.type == mDNSAddrType_IPv4 &&
            dns_serve_zone(&message, sent->bytes, sent->size, code))
            world_answer(sent, message.bytes, message.size);
        free(sent);
    }
}

/* A DNS server that knows each name: an address, or bytes of the input. */
static void reply(struct input data)
{
    static struct message message;
    struct sent *sent;

    while ((sent = world_sent()) != NULL) {
        char name[256];
        uint16_t type;
        if (!mDNSIPPortIsZero(sent->from_port) && dns_asks(sent->bytes, sent->size, name, &type)) {
            size_t place;
            dns_begin(&message, dns_get16(sent->bytes), RESPONSE);
            dns_question(&message, name, type);
            place = dns_record(&message, ANSWER, name, type, IN, 60);
            if (type == A)
                dns_put(&message, "\xc6\x33\x64\x01", 4);
            else
                dns_put(&message, data.bytes, data.size);
            dns_end(&message, place);
            world_answer(sent, message.bytes, message.size);
        }
        free(sent);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    struct input input = {bytes, size};

    world_open(NULL, 1000);
    for (size_t i = 0; i < 6; i++)
        clients[i] = -1;
    for (int step = 0; step < 48 && input.size > 0; step++) {
        uint8_t what = next(&input);
        size_t which = what >> 4 & 7;
        which = which < 6 ? which : 0;
        if (clients[which] < 0) {
            world_uid = what & 0x80 ? 0 : 501;
            clients[which] = world_client();
        }
        switch (what % 8) {
        case 0:
        case 1:
        case 2:
            request(clients[which], &input);
            break;
        case 3: {
            struct input piece = part(&input, next(&input));
            client_send(clients[which], piece.bytes, piece.size);
            break;
        }
        case 4:
            drop(which);
            break;
        case 5:
            what = next(&input);
            if (what >= 240)
                serve_zone(what & 15);
            else if (what >= 219 && what < 235)
                serve_zone((uint8_t)(BEHIND_ROUTER | (what - 219)));
            else if (what >= 236)
                change(what & 3);
            else if (what == 235)
                world_describe();
            else
                world_run(what < 128 ? what * 8 : (what - 127) * 500);
            break;
        case 6:
            reply(part(&input, next(&input)));
            break;
        case 7: {
            static char answers[65536];
            while (recv(clients[which], answers, sizeof(answers), MSG_DONTWAIT) > 0)
                ;
            break;
        }
        }
        world_run(0);
    }
    for (size_t i = 0; i < 6; i++)
        drop(i);
    world_run(0);
    finish();
    return 0;
}
