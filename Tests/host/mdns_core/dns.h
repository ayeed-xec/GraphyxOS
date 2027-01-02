/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DNS messages by hand, from RFC 1035 and RFC 2782, with nothing of mDNSResponder, so
 * that an error in its own writer and reader does not hide itself.
 */

#ifndef DNS_H
#define DNS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { A = 1, NS = 2, CNAME = 5, SOA = 6, PTR = 12, TXT = 16, AAAA = 28, SRV = 33 };
enum { IN = 1, FLUSH = 0x8000 };
enum { UPDATE = 5 }; /* what the message is for, in place of a question */
enum { QUESTION, ANSWER, AUTHORITY, ADDITIONAL };
enum { RESPONSE = 0x8180, TRUNCATED = 0x0200, AUTHORITATIVE = 0x8400, NXDOMAIN = 3, SERVFAIL = 2 };

struct message {
    size_t size;
    uint8_t bytes[65536];
};

void dns_begin(struct message *message, uint16_t id, uint16_t flags);
void dns_put(struct message *message, const void *bytes, size_t size);
void dns_put16(struct message *message, uint16_t number);
void dns_put32(struct message *message, uint32_t number);
void dns_name(struct message *message, const char *name);
void dns_question(struct message *message, const char *name, uint16_t type);
/* A record up to its data; the data goes between dns_record() and dns_end(). */
size_t dns_record(struct message *message, int section, const char *name, uint16_t type,
                  uint16_t class, uint32_t ttl);
void dns_end(struct message *message, size_t place);
void dns_a(struct message *message, const char *name, uint32_t ttl, uint8_t last);
void dns_alias(struct message *message, const char *name, uint32_t ttl, const char *target);
void dns_soa(struct message *message, const char *zone, uint32_t ttl, uint32_t minimum);

uint16_t dns_get16(const uint8_t *bytes);
/* The name at a place without compression, as text; where it ends, or 0. */
size_t dns_read_name(const uint8_t *bytes, size_t size, size_t place, char name[256]);
/* The answer of a server where each name is a zone that takes updates (RFC 2136), which it
   answers with a code; false for a message that asks nothing. With BEHIND_ROUTER it is not
   on the link, and this machine needs a port of its router for a service. */
enum { BEHIND_ROUTER = 0x10 };
bool dns_serve_zone(struct message *reply, const uint8_t *bytes, size_t size, uint8_t code);
/* Whether the message asks one question, and which. */
bool dns_asks(const uint8_t *bytes, size_t size, char name[256], uint16_t *type);

#endif
