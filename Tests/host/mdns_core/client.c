/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "client.h"

#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "dns.h"

void put_bytes(struct request *request, const void *bytes, size_t size)
{
    if (size > sizeof(request->bytes) - request->size)
        abort();
    if (size > 0)
        memcpy(request->bytes + request->size, bytes, size);
    request->size += size;
}

void put_short(struct request *request, uint16_t number)
{
    put_bytes(request, (const uint8_t[]){(uint8_t)(number >> 8), (uint8_t)number}, 2);
}

void put_number(struct request *request, uint32_t number)
{
    put_short(request, (uint16_t)(number >> 16));
    put_short(request, (uint16_t)number);
}

void put_text(struct request *request, const char *text)
{
    put_bytes(request, text, strlen(text) + 1);
}

void put_value(struct request *request, uint16_t type, uint32_t number)
{
    put_short(request, type);
    put_short(request, 4);
    put_number(request, number);
}

void request_begin(struct request *request, uint32_t op, uint32_t flags, uint64_t context,
                   uint32_t record)
{
    request->size = 0;
    put_number(request, 1);
    put_number(request, 0);
    put_number(request, flags);
    put_number(request, op);
    put_bytes(request, &context, sizeof(context)); /* the server sends it back as it is */
    put_number(request, record);
}

void request_done(struct request *request)
{
    size_t size = request->size;

    request->size = 4;
    put_number(request, (uint32_t)(size - HEADER));
    request->size = size;
}

void ask_record(struct request *request, uint32_t flags, uint64_t context, const char *name,
                uint16_t type)
{
    request_begin(request, QUERY, flags, context, 0);
    put_number(request, 0);
    put_number(request, 0);
    put_text(request, name);
    put_short(request, type);
    put_short(request, IN);
    request_done(request);
}

void ask_addresses(struct request *request, uint32_t flags, uint64_t context, const char *name)
{
    request_begin(request, ADDRESSES, flags, context, 0);
    put_number(request, 0);
    put_number(request, 0);
    put_number(request, 1); /* IPv4 */
    put_text(request, name);
    request_done(request);
}

bool client_send(int fd, const void *bytes, size_t size)
{
    return send(fd, bytes, size, MSG_NOSIGNAL) == (ssize_t)size;
}

bool client_send_with(int fd, const void *bytes, size_t size, const int *carried, size_t count)
{
    union {
        struct cmsghdr header;
        char room[CMSG_SPACE(16 * sizeof(int))];
    } control;
    struct iovec vector = {(void *)bytes, size};
    struct msghdr message = {.msg_iov = &vector,
                             .msg_iovlen = 1,
                             .msg_control = control.room,
                             .msg_controllen = CMSG_SPACE(count * sizeof(int))};

    memset(&control, 0, sizeof(control));
    control.header.cmsg_level = SOL_SOCKET;
    control.header.cmsg_type = SCM_RIGHTS;
    control.header.cmsg_len = CMSG_LEN(count * sizeof(int));
    memcpy(CMSG_DATA(&control.header), carried, count * sizeof(int));
    return sendmsg(fd, &message, MSG_NOSIGNAL) == (ssize_t)size;
}

static uint32_t number(const uint8_t *bytes)
{
    return (uint32_t)dns_get16(bytes) << 16 | dns_get16(bytes + 2);
}

bool client_error(int fd, int32_t *error)
{
    uint8_t bytes[4];

    if (recv(fd, bytes, sizeof(bytes), MSG_DONTWAIT | MSG_PEEK) != sizeof(bytes))
        return false;
    recv(fd, bytes, sizeof(bytes), 0);
    *error = (int32_t)number(bytes);
    return true;
}

bool client_answer(int fd, struct answer *answer)
{
    uint8_t header[HEADER + 12];
    size_t size;

    if (recv(fd, header, sizeof(header), MSG_DONTWAIT | MSG_PEEK) != sizeof(header))
        return false;
    recv(fd, header, sizeof(header), 0);
    size = number(header + 4);
    if (number(header) != 1 || size < 12 || size - 12 > sizeof(answer->bytes))
        abort();
    answer->op = number(header + 12);
    memcpy(&answer->context, header + 16, sizeof(answer->context));
    answer->flags = number(header + 28);
    answer->interface = number(header + 32);
    answer->error = (int32_t)number(header + 36);
    answer->size = size - 12;
    return answer->size == 0 ||
           recv(fd, answer->bytes, answer->size, MSG_WAITALL) == (ssize_t)answer->size;
}

bool client_closed(int fd)
{
    uint8_t byte;
    ssize_t size = recv(fd, &byte, 1, MSG_DONTWAIT | MSG_PEEK);

    /* A reset, when the server had not read everything. */
    return size == 0 || (size < 0 && recv(fd, &byte, 1, MSG_DONTWAIT | MSG_PEEK) == 0);
}
