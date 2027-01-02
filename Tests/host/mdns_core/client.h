/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A program that talks to mDNSResponder, from the message format of dnssd_ipc.h: a header
 * of 28 bytes and the values of the request, with the first byte of a number first.
 */

#ifndef CLIENT_H
#define CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    CONNECTION = 1,
    REGISTER_RECORD,
    REMOVE_RECORD,
    ENUMERATE,
    REGISTER_SERVICE,
    BROWSE,
    RESOLVE,
    QUERY,
    RECONFIRM,
    ADD_RECORD,
    UPDATE_RECORD,
    SET_DOMAIN,
    GET_PROPERTY,
    MAP_PORT,
    ADDRESSES,
    DELEGATE = 19,
    CANCEL = 63,
    SERVICE_REPLY = 65,
    BROWSE_REPLY = 66,
    RESOLVE_REPLY = 67,
    QUERY_REPLY = 68,
    RECORD_REPLY = 69,
    ADDRESS_REPLY = 72,
    ERROR_REPLY = 73
};
enum { NO_ERROR_SOCKET = 4 }; /* errors come as a message */
enum { MORE_VALUES = 2 };     /* typed values follow those of the request */
enum { RECORD_TIME = 5, HOST_KEY = 11 };
enum { HEADER = 28 };

struct request {
    size_t size;
    uint8_t bytes[80000];
};

struct answer {
    uint32_t op, flags, interface;
    int32_t error;
    uint64_t context;
    size_t size; /* of what follows the three numbers */
    uint8_t bytes[70000];
};

/* A request is its header, and what put_...() adds; request_done() sets its size. */
void request_begin(struct request *request, uint32_t op, uint32_t flags, uint64_t context,
                   uint32_t record);
void put_number(struct request *request, uint32_t number);
void put_short(struct request *request, uint16_t number);
void put_text(struct request *request, const char *text);
void put_bytes(struct request *request, const void *bytes, size_t size);
void put_value(struct request *request, uint16_t type, uint32_t number);
void request_done(struct request *request);

/* The usual ones, whole. */
void ask_record(struct request *request, uint32_t flags, uint64_t context, const char *name,
                uint16_t type);
void ask_addresses(struct request *request, uint32_t flags, uint64_t context, const char *name);

bool client_send(int fd, const void *bytes, size_t size);
/* With a descriptor beside the bytes, as the library sends the socket for the error. */
bool client_send_with(int fd, const void *bytes, size_t size, const int *carried, size_t count);
/* The error of a request that is alone on its connection; false when there is none yet. */
bool client_error(int fd, int32_t *error);
bool client_answer(int fd, struct answer *answer);
/* Whether the other end was closed, with nothing left to read. */
bool client_closed(int fd);

#endif
