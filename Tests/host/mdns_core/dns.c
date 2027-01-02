/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "dns.h"

#include <stdlib.h>
#include <string.h>

void dns_put(struct message *message, const void *bytes, size_t size)
{
    if (size > sizeof(message->bytes) - message->size)
        abort();
    if (size > 0)
        memcpy(message->bytes + message->size, bytes, size);
    message->size += size;
}

void dns_put16(struct message *message, uint16_t number)
{
    dns_put(message, (const uint8_t[]){(uint8_t)(number >> 8), (uint8_t)number}, 2);
}

void dns_put32(struct message *message, uint32_t number)
{
    dns_put16(message, (uint16_t)(number >> 16));
    dns_put16(message, (uint16_t)number);
}

void dns_begin(struct message *message, uint16_t id, uint16_t flags)
{
    message->size = 0;
    dns_put16(message, id);
    dns_put16(message, flags);
    dns_put(message, (const uint8_t[8]){0}, 8);
}

/* Dots separate labels; there is no escape. */
void dns_name(struct message *message, const char *name)
{
    while (*name != '\0') {
        size_t size = strcspn(name, ".");
        dns_put(message, (const uint8_t[]){(uint8_t)size}, 1);
        dns_put(message, name, size);
        name += size + (name[size] == '.');
    }
    dns_put(message, "", 1);
}

static void count(struct message *message, int section)
{
    uint8_t *place = message->bytes + 4 + 2 * section;
    uint16_t number = (uint16_t)(dns_get16(place) + 1);

    place[0] = (uint8_t)(number >> 8);
    place[1] = (uint8_t)number;
}

void dns_question(struct message *message, const char *name, uint16_t type)
{
    dns_name(message, name);
    dns_put16(message, type);
    dns_put16(message, IN);
    count(message, QUESTION);
}

size_t dns_record(struct message *message, int section, const char *name, uint16_t type,
                  uint16_t class, uint32_t ttl)
{
    dns_name(message, name);
    dns_put16(message, type);
    dns_put16(message, class);
    dns_put32(message, ttl);
    dns_put16(message, 0);
    count(message, section);
    return message->size;
}

void dns_end(struct message *message, size_t place)
{
    size_t size = message->size - place;

    message->bytes[place - 2] = (uint8_t)(size >> 8);
    message->bytes[place - 1] = (uint8_t)size;
}

/* 198.51.100.<last>, from the addresses for examples (RFC 5737). */
void dns_a(struct message *message, const char *name, uint32_t ttl, uint8_t last)
{
    size_t place = dns_record(message, ANSWER, name, A, IN, ttl);

    dns_put(message, (const uint8_t[]){198, 51, 100, last}, 4);
    dns_end(message, place);
}

void dns_alias(struct message *message, const char *name, uint32_t ttl, const char *target)
{
    size_t place = dns_record(message, ANSWER, name, CNAME, IN, ttl);

    dns_name(message, target);
    dns_end(message, place);
}

static void put_soa(struct message *message, int section, const char *zone, uint32_t ttl,
                    uint32_t minimum)
{
    size_t place = dns_record(message, section, zone, SOA, IN, ttl);

    dns_name(message, "ns.example");
    dns_name(message, "admin.example");
    dns_put32(message, 1);
    dns_put32(message, 7200);
    dns_put32(message, 900);
    dns_put32(message, 1209600);
    dns_put32(message, minimum);
    dns_end(message, place);
}

void dns_soa(struct message *message, const char *zone, uint32_t ttl, uint32_t minimum)
{
    put_soa(message, AUTHORITY, zone, ttl, minimum);
}

bool dns_serve_zone(struct message *reply, const uint8_t *bytes, size_t size, uint8_t code)
{
    char name[256];
    uint16_t type;
    size_t place;

    if (!dns_asks(bytes, size, name, &type))
        return false;
    if ((bytes[2] >> 3 & 15) == UPDATE) {
        dns_begin(reply, dns_get16(bytes), (uint16_t)(0x8000 | UPDATE << 11 | (code & 15)));
        dns_question(reply, name, type);
        return true;
    }
    dns_begin(reply, dns_get16(bytes), RESPONSE);
    dns_question(reply, name, type);
    switch (type) {
    case SOA:
        put_soa(reply, ANSWER, name, 60, 60);
        break;
    case SRV:
        place = dns_record(reply, ANSWER, name, SRV, IN, 60);
        dns_put32(reply, 0);
        dns_put16(reply, 53);
        dns_name(reply, "ns.example");
        dns_end(reply, place);
        break;
    case A:
        place = dns_record(reply, ANSWER, name, A, IN, 60);
        dns_put(reply, (code & BEHIND_ROUTER) != 0 ? "\xc6\x33\x64\x35" : "\x0a\x01\x02\x35", 4);
        dns_end(reply, place);
        break;
    case PTR:
        place = dns_record(reply, ANSWER, name, PTR, IN, 60);
        dns_name(reply, "host.example.com");
        dns_end(reply, place);
        break;
    default:
        dns_soa(reply, name, 60, 60);
        break;
    }
    return true;
}

uint16_t dns_get16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] << 8 | bytes[1]);
}

size_t dns_read_name(const uint8_t *bytes, size_t size, size_t place, char name[256])
{
    size_t length = 0;

    while (place < size && bytes[place] != 0) {
        size_t label = bytes[place++];
        if (label > 63 || label > size - place || length + label + 1 > 255)
            return 0;
        if (length > 0)
            name[length++] = '.';
        memcpy(name + length, bytes + place, label);
        length += label;
        place += label;
    }
    name[length] = '\0';
    return place < size ? place + 1 : 0;
}

bool dns_asks(const uint8_t *bytes, size_t size, char name[256], uint16_t *type)
{
    size_t end;

    if (size < 12 || (bytes[2] & 0x80) != 0 || dns_get16(bytes + 4) != 1)
        return false;
    end = dns_read_name(bytes, size, 12, name);
    if (end == 0 || size - end < 4)
        return false;
    *type = dns_get16(bytes + end);
    return true;
}
