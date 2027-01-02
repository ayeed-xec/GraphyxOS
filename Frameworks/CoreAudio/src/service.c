// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "service.h"

#include <mach/mach_vm.h>
#include <mach/mig.h>
#include <mach/mig_errors.h>
#include <mach/notify.h>
#include <pthread.h>
#include <servers/bootstrap.h>
#include <string.h>

#include "client.h"
#include "listeners.h"
#include "system.h"
#include "transport/port.h"

#define NOTICES 16u // that wait in the kernel; after that the service says that some were lost

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
// When the service goes, its name stays a dead one and is never given back: some thread may just be
// about to send to it, and the same name must not be another port then.
static mach_port_t connection;
static mach_port_t notices;

// Sends what is in the buffer and waits for the answer in it. False when none came.
static bool talk(union audio_port_buffer *buffer)
{
    mach_msg_header_t *header = &buffer->header;
    const mach_port_t reply = mig_get_reply_port();
    header->msgh_bits = MACH_MSGH_BITS_SET(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE, 0,
                                           header->msgh_bits & MACH_MSGH_BITS_COMPLEX);
    header->msgh_local_port = reply;
    const mach_msg_return_t result =
        mach_msg(header, MACH_SEND_MSG | MACH_RCV_MSG, header->msgh_size, sizeof *buffer, reply,
                 MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
    if (result != MACH_MSG_SUCCESS) {
        // Whatever happened, no late answer is taken for that of the next question.
        mig_dealloc_reply_port(reply);
        return false;
    }
    mig_put_reply_port(reply);
    return true;
}

static void hear_end(mach_port_name_t name)
{
    pthread_mutex_lock(&lock);
    const bool ours = name == connection;
    connection = ours ? MACH_PORT_NULL : connection;
    pthread_mutex_unlock(&lock);
    if (ours) {
        client_lost();
    }
}

// The service says something without being asked, or the kernel says that it has gone.
static void hear(void *nothing)
{
    (void)nothing;
    static union audio_port_buffer buffer;
    for (;;) {
        const mach_msg_return_t result = mach_msg(&buffer.header, MACH_RCV_MSG, 0, sizeof buffer,
                                                  notices, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        if (result != MACH_MSG_SUCCESS) {
            continue;
        }
        if (buffer.header.msgh_id == AUDIO_PORT_NOTICE &&
            (buffer.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
            notices_take(buffer.bytes + sizeof buffer.header,
                         buffer.header.msgh_size - sizeof buffer.header);
        }
        else if (buffer.header.msgh_id == MACH_NOTIFY_DEAD_NAME &&
                 buffer.header.msgh_size >= offsetof(mach_dead_name_notification_t, trailer)) {
            hear_end(((const mach_dead_name_notification_t *)&buffer)->not_port);
        }
        mach_msg_destroy(&buffer.header);
    }
}

static bool begin_hearing(void)
{
    if (notices != MACH_PORT_NULL) {
        return true;
    }
    mach_port_options_t options = {.flags = MPO_QLIMIT, .mpl = {.mpl_qlimit = NOTICES}};
    if (mach_port_construct(mach_task_self(), &options, 0, &notices) != KERN_SUCCESS) {
        notices = MACH_PORT_NULL;
        return false;
    }
    if (!system_thread("com.apple.audio.service", hear, NULL)) {
        mach_port_destruct(mach_task_self(), notices, 0, 0);
        notices = MACH_PORT_NULL;
        return false;
    }
    return true;
}

static mach_port_t connect(void)
{
    mach_port_t service = MACH_PORT_NULL;
    if (!begin_hearing() ||
        bootstrap_look_up(bootstrap_port, AUDIO_PORT_NAME, &service) != KERN_SUCCESS) {
        return MACH_PORT_NULL;
    }
    union audio_port_buffer buffer;
    *(struct audio_port_connect *)&buffer = (struct audio_port_connect){
        .header =
            audio_port_header(service, 0, sizeof(struct audio_port_connect), AUDIO_PORT_CONNECT),
        .body = {1},
        .notices = audio_port_right(notices, MACH_MSG_TYPE_MAKE_SEND),
        .version = AUDIO_PORT_VERSION};
    buffer.header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
    mach_port_t right = MACH_PORT_NULL;
    if (talk(&buffer)) {
        struct audio_port_accept *accept = (struct audio_port_accept *)&buffer;
        if (audio_port_is(&buffer.header, AUDIO_PORT_ACCEPT, sizeof *accept, 1)) {
            right = accept->connection.name;
            accept->connection.name = MACH_PORT_NULL;
        }
        mach_msg_destroy(&buffer.header);
    }
    audio_port_release(service);
    mach_port_t before = MACH_PORT_NULL;
    if (MACH_PORT_VALID(right) &&
        mach_port_request_notification(mach_task_self(), right, MACH_NOTIFY_DEAD_NAME, 1, notices,
                                       MACH_MSG_TYPE_MAKE_SEND_ONCE, &before) != KERN_SUCCESS) {
        audio_port_release(right);
        return MACH_PORT_NULL;
    }
    return right;
}

static mach_port_t get_connection(void)
{
    pthread_mutex_lock(&lock);
    if (connection == MACH_PORT_NULL) {
        connection = connect();
    }
    const mach_port_t right = connection;
    pthread_mutex_unlock(&lock);
    return right;
}

bool service_ask(const void *question, size_t size, void *answer, size_t *answer_size)
{
    *answer_size = 0;
    const mach_port_t to = get_connection();
    if (!MACH_PORT_VALID(to) || size > AUDIO_MESSAGE_MOST) {
        return false;
    }
    union audio_port_buffer buffer;
    buffer.header = audio_port_header(to, 0, sizeof buffer.header + size, AUDIO_PORT_QUESTION);
    memcpy(buffer.bytes + sizeof buffer.header, question, size);
    if (!talk(&buffer)) {
        return false;
    }
    const size_t got = buffer.header.msgh_size - sizeof buffer.header;
    const bool good = buffer.header.msgh_id == AUDIO_PORT_ANSWER &&
                      (buffer.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0 &&
                      got <= AUDIO_MESSAGE_MOST;
    if (good) {
        memcpy(answer, buffer.bytes + sizeof buffer.header, got);
        *answer_size = got;
    }
    mach_msg_destroy(&buffer.header);
    return good;
}

static void *map(mach_port_t right, size_t size, vm_prot_t protection)
{
    mach_vm_address_t address = 0;
    return MACH_PORT_VALID(right) &&
                   mach_vm_map(mach_task_self(), &address, mach_vm_round_page(size), 0,
                               VM_FLAGS_ANYWHERE, right, 0, FALSE, protection, protection,
                               VM_INHERIT_NONE) == KERN_SUCCESS
               ? (void *)(uintptr_t)address
               : NULL;
}

static void unmap(const void *memory, size_t size)
{
    if (memory != NULL) {
        mach_vm_deallocate(mach_task_self(), (mach_vm_address_t)(uintptr_t)memory,
                           mach_vm_round_page(size));
    }
}

bool service_map(AudioObjectID device, size_t ring_size, void **ring,
                 const struct audio_clock_page **page)
{
    *ring = NULL;
    *page = NULL;
    union audio_port_buffer buffer;
    const mach_port_t to = get_connection();
    if (!MACH_PORT_VALID(to)) {
        return false;
    }
    *(struct audio_port_map *)&buffer = (struct audio_port_map){
        audio_port_header(to, 0, sizeof(struct audio_port_map), AUDIO_PORT_MAP), device};
    if (!talk(&buffer)) {
        return false;
    }
    const struct audio_port_mapped *mapped = (const struct audio_port_mapped *)&buffer;
    if (audio_port_is(&buffer.header, AUDIO_PORT_MAPPED, sizeof *mapped, 2) &&
        mapped->ring_size == ring_size) {
        *ring = map(mapped->ring.name, ring_size, VM_PROT_READ | VM_PROT_WRITE);
        *page = map(mapped->page.name, sizeof **page, VM_PROT_READ);
    }
    mach_msg_destroy(&buffer.header);
    if (*ring != NULL && *page != NULL) {
        return true;
    }
    service_unmap(device, ring_size, *ring, *page);
    *ring = NULL;
    *page = NULL;
    return false;
}

void service_unmap(AudioObjectID device, size_t ring_size, void *ring,
                   const struct audio_clock_page *page)
{
    (void)device;
    unmap(ring, ring_size);
    unmap(page, sizeof *page);
}
