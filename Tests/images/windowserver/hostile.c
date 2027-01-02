// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A program that means harm, and what the transport takes the kernel to do (the points marked [K]
// in Docs/design/WINDOWSERVER-TRANSPORT.md).

#include <fcntl.h>
#include <mach/mach_vm.h>
#include <mach/mk_timer.h>
#include <mach/notify.h>
#include <mach/semaphore.h>
#include <mach/task.h>
#include <mach_debug/ipc_info.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "IOSurfaceConnection.h"
#include "roles.h"
#include "ws_port_memory.h"
#include "ws_port_message.h"

static struct role role;
static union ws_port_buffer out;
static union ws_port_buffer in;

static mach_port_t receive_right(void)
{
    mach_port_t port = MACH_PORT_NULL;
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS);
    return port;
}

static mach_port_t queue_new(void) // with one right to send to it
{
    mach_port_t port = receive_right();
    CHECK(mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) ==
          KERN_SUCCESS);
    return port;
}

static void queue_end(mach_port_t port)
{
    mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
}

static mach_msg_return_t send(mach_msg_header_t *message, uint32_t milliseconds)
{
    return mach_msg(message, MACH_SEND_MSG | MACH_SEND_TIMEOUT, message->msgh_size, 0,
                    MACH_PORT_NULL, milliseconds, MACH_PORT_NULL);
}

static mach_msg_return_t receive(mach_port_t port, uint32_t milliseconds)
{
    return mach_msg(&in.header, WS_PORT_RECEIVE_OPTIONS | MACH_RCV_TIMEOUT, 0, sizeof in, port,
                    milliseconds, MACH_PORT_NULL);
}

static mach_port_type_t type_of(mach_port_t name) // 0: there is no such name
{
    mach_port_type_t type = 0;
    return mach_port_type(mach_task_self(), name, &type) == KERN_SUCCESS ? type : 0;
}

static uint32_t object_of(mach_port_t name)
{
    natural_t type = 12345;
    mach_vm_address_t address = 0;
    CHECK(mach_port_kobject(mach_task_self(), name, &type, &address) == KERN_SUCCESS);
    return type;
}

// ---- hostile ----

static uint32_t server_epoch;

// Whatever was sent: the same server is there, and answers.
static void server_lives(void)
{
    struct state state = {0};
    CHECK(state_ask(role.control, &state, 10000));
    CHECK(state.epoch == server_epoch);
    server_epoch = state.epoch != 0 ? state.epoch : server_epoch;
}

static void connect_with(mach_port_t name, uint32_t how, uint32_t version)
{
    struct ws_port_connect message = {
        .header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | MACH_MSGH_BITS_COMPLEX,
                   .msgh_size = sizeof message,
                   .msgh_remote_port = role.service,
                   .msgh_id = WS_PORT_CONNECT_ID},
        .body = {1},
        .client = {.name = name, .disposition = how & 0xff, .type = MACH_MSG_PORT_DESCRIPTOR},
        .version = version};
    if (send(&message.header, 5000) != MACH_MSG_SUCCESS) {
        CHECK(!"the CONNECT was sent");
        mach_msg_destroy(&message.header);
    }
}

static mach_port_t connection_new(mach_port_t port) // the right to the server's end
{
    connect_with(port, MACH_MSG_TYPE_MAKE_SEND, WS_PORT_VERSION);
    mach_msg_return_t result = receive(port, 10000);
    CHECK(result == MACH_MSG_SUCCESS && in.header.msgh_id == WS_PORT_ACCEPT_ID);
    if (result != MACH_MSG_SUCCESS)
        return MACH_PORT_NULL;
    CHECK(((const struct ws_port_accept *)&in)->status == WS_OK);
    mach_port_t connection = ws_port_take_right(&in.header);
    CHECK(MACH_PORT_VALID(connection));
    mach_msg_destroy(&in.header);
    return connection;
}

// The server let the connection go: the right to it is dead.
static bool ended(mach_port_t connection)
{
    for (int i = 0; i < 500; i++) {
        if ((type_of(connection) & MACH_PORT_TYPE_DEAD_NAME) != 0)
            return true;
        usleep(10000);
    }
    return false;
}

static size_t hello(uint8_t bytes[128])
{
    struct ws_message message = {.type = WS_MSG_HELLO, .serial = 1};
    message.u.hello.version_min = WS_WIRE_VERSION;
    message.u.hello.version_max = WS_WIRE_VERSION;
    return ws_wire_encode(&message, bytes, 128);
}

static mach_port_t memory_right(void *address, mach_vm_size_t size)
{
    memory_object_size_t length = size;
    mach_port_t right = MACH_PORT_NULL;
    CHECK(mach_make_memory_entry_64(mach_task_self(), &length,
                                    (memory_object_offset_t)(uintptr_t)address, VM_PROT_READ,
                                    &right, MACH_PORT_NULL) == KERN_SUCCESS);
    return right;
}

// Whether the server maps such memory, or refuses the surface.
static void surface_offer_of(mach_port_t connection, mach_port_t port, mach_port_t right,
                             uint32_t serial, uint32_t side, bool taken)
{
    uint8_t bytes[128];
    struct ws_message message = {.type = WS_MSG_ADD_SURFACE, .serial = serial};
    message.u.add_surface = (struct ws_surface_info){
        .surface = serial, .width = side, .height = side, .row_bytes = side * 4};
    size_t length = ws_wire_encode(&message, bytes, sizeof bytes);
    ws_port_write(&out, connection, bytes, length, right);
    CHECK(send(&out.header, 5000) == MACH_MSG_SUCCESS);
    for (;;) {
        if (receive(port, 10000) != MACH_MSG_SUCCESS) {
            CHECK(!"an answer to ADD_SURFACE");
            return;
        }
        struct ws_port_content content = ws_port_read(&in.header);
        struct ws_message answer;
        bool found = content.kind == WS_PORT_MESSAGE &&
                     ws_wire_decode(content.bytes, content.length, &answer) == WS_OK &&
                     answer.type == WS_MSG_REPLY && answer.serial == serial;
        mach_msg_destroy(&in.header);
        if (!found)
            continue;
        CHECK((answer.u.reply.status == WS_OK) == taken);
        return;
    }
}

static void surface_offer(mach_port_t connection, mach_port_t port, mach_port_t right,
                          uint32_t serial, bool taken)
{
    surface_offer_of(connection, port, right, serial, 8, taken);
}

// Memory of as many pieces as it has pages. Every piece would be an entry in the server's map, and
// the time to make, to look at and to end them all would be taken from every other program.
static uint32_t pieces(mach_port_t connection, mach_port_t port, uint32_t serial)
{
    enum { SIDE = 4096, OFFERS = 5 };
    const mach_port_t self = mach_task_self();
    const mach_vm_size_t size = (mach_vm_size_t)SIDE * SIDE * 4;
    uint64_t whole = 0, broken = 0, made = 0;
    for (int i = 0; i < OFFERS; i++) {
        struct ws_port_memory *memory = ws_port_memory_create(size);
        mach_port_t right = ws_port_memory_right(memory);
        CHECK(mach_port_mod_refs(self, right, MACH_PORT_RIGHT_SEND, 1) == KERN_SUCCESS);
        const uint64_t start = ws_port_now();
        surface_offer_of(connection, port, right, serial++, SIDE, true);
        whole += ws_port_now() - start;
        ws_port_memory_release(memory);
    }
    mach_vm_address_t address = 0;
    CHECK(mach_vm_allocate(self, &address, size, VM_FLAGS_ANYWHERE) == KERN_SUCCESS);
    for (mach_vm_size_t at = 0; at < size; at += 2 * vm_page_size)
        CHECK(mach_vm_protect(self, address + at, vm_page_size, FALSE, VM_PROT_READ) ==
              KERN_SUCCESS);
    for (int i = 0; i < OFFERS; i++) {
        memory_object_size_t length = size;
        mach_port_t right = MACH_PORT_NULL;
        const uint64_t begun = ws_port_now();
        CHECK(mach_make_memory_entry_64(self, &length, address, MAP_MEM_VM_SHARE | VM_PROT_READ,
                                        &right, MACH_PORT_NULL) == KERN_SUCCESS &&
              length == size);
        const uint64_t start = ws_port_now();
        made += start - begun;
        surface_offer_of(connection, port, right, serial++, SIDE, false);
        broken += ws_port_now() - start;
    }
    mach_vm_deallocate(self, address, size);
    printf(
        "windowserver: 64 MiB are taken in %llu us; of %llu pieces they are made in %llu us, and "
        "refused in %llu\n",
        (unsigned long long)whole / OFFERS / 1000, (unsigned long long)(size / vm_page_size),
        (unsigned long long)made / OFFERS / 1000, (unsigned long long)broken / OFFERS / 1000);
    // The kernel frees the pieces when the server lets go of the right. That must cost the one who
    // makes them more than the server.
    CHECK(broken < made);
    return serial;
}

static mach_port_t iosurface(uint32_t row_bytes, uint32_t format, uint32_t *number)
{
    const struct IOSurfaceCreateRequest request = {
        .whole = {.width = 8, .height = 8, .bytesPerElement = 4, .bytesPerRow = row_bytes},
        .pixelFormat = format};
    struct IOSurfaceInfo info;
    uint32_t right = MACH_PORT_NULL;
    CHECK(connection_create(&request, &info) == KERN_SUCCESS &&
          connection_call(kIOSurfaceMethodMakePort, info.identifier, 0, &right) == KERN_SUCCESS);
    CHECK(object_of(right) == IPC_OTYPE_IOKIT_IDENT);
    *number = info.identifier;
    return right;
}

// The other kind of memory, whose maker says less than the message or takes it back.
static uint32_t iosurfaces(mach_port_t connection, mach_port_t port, uint32_t serial)
{
    enum { BGRA = 0x42475241, VOLATILE = 1, KEEP_CURRENT = 3 };
    const mach_port_t self = mach_task_self();
    uint32_t number, before;
    mach_port_t right = iosurface(32, BGRA, &number);
    for (int i = 0; i < 20; i++) { // main.c counts the server's rights afterwards
        CHECK(mach_port_mod_refs(self, right, MACH_PORT_RIGHT_SEND, 1) == KERN_SUCCESS);
        surface_offer(connection, port, right, serial++, true);
    }
    // The server reads it, so its maker cannot let the kernel empty it.
    CHECK(connection_call(kIOSurfaceMethodSetPurgeable, number, VOLATILE, &before) != KERN_SUCCESS);
    CHECK(connection_call(kIOSurfaceMethodSetPurgeable, number, KEEP_CURRENT, &before) ==
              KERN_SUCCESS &&
          before == 0);
    mach_port_deallocate(self, right);
    CHECK(connection_call(kIOSurfaceMethodRelease, number, 0, NULL) == KERN_SUCCESS);

    surface_offer(connection, port, iosurface(64, BGRA, &number), serial++, false);
    surface_offer(connection, port, iosurface(32, 0x34323076, &number), serial++, false);
    right = iosurface(32, BGRA, &number);
    CHECK(connection_call(kIOSurfaceMethodSetPurgeable, number, VOLATILE, &before) == KERN_SUCCESS);
    surface_offer(connection, port, right, serial++, false);
    return serial;
}

static void surfaces(void)
{
    const mach_port_t self = mach_task_self();
    uint8_t bytes[128];
    mach_port_t port = receive_right();
    mach_port_t connection = connection_new(port);
    size_t length = hello(bytes);
    ws_port_write(&out, connection, bytes, length, MACH_PORT_NULL);
    CHECK(send(&out.header, 5000) == MACH_MSG_SUCCESS);
    uint32_t serial = 2;

    struct ws_port_memory *memory = ws_port_memory_create(4096);
    mach_port_t right = ws_port_memory_right(memory);
    CHECK(object_of(right) == IPC_OTYPE_NAMED_ENTRY);
    CHECK(mach_port_mod_refs(self, right, MACH_PORT_RIGHT_SEND, 1) == KERN_SUCCESS);
    surface_offer(connection, port, right, serial++, true);
    ws_port_memory_release(memory);

    // A file's: its owner could make it shorter, and a read would end the server.
    int file = open("/sbin/launchd", O_RDONLY);
    void *mapped = mmap(NULL, vm_page_size, PROT_READ, MAP_SHARED, file, 0);
    CHECK(mapped != MAP_FAILED);
    surface_offer(connection, port, memory_right(mapped, vm_page_size), serial++, false);
    munmap(mapped, vm_page_size);
    close(file);

    // What the kernel may empty at any time.
    mach_vm_address_t address = 0;
    CHECK(mach_vm_allocate(self, &address, vm_page_size, VM_FLAGS_ANYWHERE | VM_FLAGS_PURGABLE) ==
          KERN_SUCCESS);
    surface_offer(connection, port, memory_right((void *)(uintptr_t)address, vm_page_size),
                  serial++, false);
    mach_vm_deallocate(self, address, vm_page_size);

    // No memory at all.
    mach_port_t clock = MACH_PORT_NULL;
    CHECK(host_get_clock_service(mach_host_self(), SYSTEM_CLOCK, &clock) == KERN_SUCCESS);
    surface_offer(connection, port, clock, serial++, false);
    serial = pieces(connection, port, serial);
    iosurfaces(connection, port, serial);
    ws_port_release(connection);
    queue_end(port);
}

static void messages(void)
{
    enum { SHAPES = 9 };
    static uint8_t huge[sizeof(union ws_port_buffer) + 4096];
    for (int i = 0; i < SHAPES; i++) {
        uint8_t bytes[128];
        mach_port_t port = receive_right();
        mach_port_t connection = connection_new(port);
        size_t length = hello(bytes);
        struct ws_port_surface *with = (struct ws_port_surface *)&out;
        mach_msg_header_t *message = &out.header;
        ws_port_write(&out, connection, bytes, length, MACH_PORT_NULL);
        switch (i) {
        case 0: // it wants an answer
            out.header.msgh_bits |= MACH_MSGH_BITS(0, MACH_MSG_TYPE_MAKE_SEND_ONCE);
            out.header.msgh_local_port = port;
            break;
        case 1:
            out.header.msgh_id = MACH_NOTIFY_NO_SENDERS;
            break;
        case 2:
            out.header.msgh_id = MACH_NOTIFY_DEAD_NAME;
            break;
        case 3:
            out.header.msgh_id = WS_PORT_CONNECT_ID;
            break;
        case 4: // a right to receive
            ws_port_write(&out, connection, bytes, length, role.service);
            with->memory.name = receive_right();
            with->memory.disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
            break;
        case 5: { // memory in place of a right
            struct {
                mach_msg_header_t header;
                mach_msg_body_t body;
                mach_msg_ool_descriptor_t memory[3];
            } *memory = (void *)&out;
            memory->header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
            memory->header.msgh_size = sizeof *memory;
            memory->body.msgh_descriptor_count = 3;
            for (int k = 0; k < 3; k++)
                memory->memory[k] = (mach_msg_ool_descriptor_t){.address = huge,
                                                                .size = 60000,
                                                                .copy = MACH_MSG_VIRTUAL_COPY,
                                                                .type = MACH_MSG_OOL_DESCRIPTOR};
            break;
        }
        case 6: { // many rights
            struct {
                mach_msg_header_t header;
                mach_msg_body_t body;
                mach_msg_port_descriptor_t rights[100];
            } *rights = (void *)&out;
            rights->header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
            rights->header.msgh_size = sizeof *rights;
            rights->body.msgh_descriptor_count = 100;
            for (int k = 0; k < 100; k++)
                rights->rights[k] = (mach_msg_port_descriptor_t){
                    .name = port,
                    .disposition =
                        k % 2 == 0 ? MACH_MSG_TYPE_MAKE_SEND : MACH_MSG_TYPE_MAKE_SEND_ONCE,
                    .type = MACH_MSG_PORT_DESCRIPTOR};
            break;
        }
        case 7: // longer than any
            message = (mach_msg_header_t *)huge;
            *message = out.header;
            message->msgh_size = sizeof huge;
            break;
        default: // nothing in it
            out.header.msgh_size = sizeof out.header;
            break;
        }
        CHECK(send(message, 5000) == MACH_MSG_SUCCESS);
        CHECK(ended(connection));
        ws_port_release(connection);
        queue_end(port);
        server_lives();
    }
}

static void refused(mach_port_t name, uint32_t how)
{
    connect_with(name, how, WS_PORT_VERSION);
    server_lives();
}

int hostile_main(void)
{
    const mach_port_t self = mach_task_self();
    struct state state = {0};
    role = role_take(false);
    CHECK(state_ask(role.control, &state, 10000));
    server_epoch = state.epoch;

    // To send to any of these would be the server's end.
    mach_port_t clock = MACH_PORT_NULL;
    CHECK(host_get_clock_service(mach_host_self(), SYSTEM_CLOCK, &clock) == KERN_SUCCESS);
    refused(clock, MACH_MSG_TYPE_MOVE_SEND);
    refused(mach_host_self(), MACH_MSG_TYPE_COPY_SEND);
    refused(self, MACH_MSG_TYPE_COPY_SEND);
    refused(mach_thread_self(), MACH_MSG_TYPE_COPY_SEND);
    mach_port_t timer = mk_timer_create();
    refused(timer, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    refused(timer, MACH_MSG_TYPE_MAKE_SEND);
    semaphore_t semaphore = MACH_PORT_NULL;
    CHECK(semaphore_create(self, &semaphore, SYNC_POLICY_FIFO, 0) == KERN_SUCCESS);
    refused(semaphore, MACH_MSG_TYPE_COPY_SEND);
    refused(role.service, MACH_MSG_TYPE_COPY_SEND);
    refused(role.control, MACH_MSG_TYPE_COPY_SEND);
    refused(MACH_PORT_NULL, MACH_MSG_TYPE_COPY_SEND);
    refused(MACH_PORT_DEAD, MACH_MSG_TYPE_COPY_SEND);
    refused(receive_right(), MACH_MSG_TYPE_MOVE_RECEIVE);
    mach_port_t once = receive_right();
    refused(once, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    CHECK(state_ask(role.control, &state, 10000) && state.connections == 0);
    queue_end(once);
    mk_timer_destroy(timer);
    semaphore_destroy(self, semaphore);

    mach_port_t port = receive_right();
    connect_with(port, MACH_MSG_TYPE_MAKE_SEND, WS_PORT_VERSION + 7);
    CHECK(receive(port, 10000) == MACH_MSG_SUCCESS && in.header.msgh_id == WS_PORT_ACCEPT_ID);
    CHECK(((const struct ws_port_accept *)&in)->status == WS_ERR_VERSION);
    mach_msg_destroy(&in.header);
    queue_end(port);

    messages();
    surfaces();
    server_lives();
    // It dies with a connection, and messages under way.
    port = receive_right();
    mach_port_t connection = connection_new(port);
    for (int i = 0; i < 10; i++) {
        uint8_t bytes[128];
        size_t length = hello(bytes);
        ws_port_write(&out, connection, bytes, length, MACH_PORT_NULL);
        send(&out.header, 0);
    }
    return failures != 0;
}

// ---- the kernel ----

int victim_main(void)
{
    mach_msg_header_t message = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
                                 .msgh_size = sizeof message,
                                 .msgh_remote_port = mach_task_self(),
                                 .msgh_id = WS_PORT_MESSAGE_ID};
    // mach_msg() says so too when libdispatch hands on activities, and else MACH64_SEND_ANY.
    mach_msg2(&message, MACH64_SEND_MSG | MACH64_SEND_TIMEOUT | MACH64_SEND_MQ_CALL, message,
              sizeof message, 0, MACH_PORT_NULL, 0, 0);
    return 0; // it must not come here
}

static void note(mach_port_t port, int32_t id)
{
    mach_msg_header_t message = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
                                 .msgh_size = sizeof message,
                                 .msgh_remote_port = port,
                                 .msgh_id = id};
    CHECK(send(&message, 0) == MACH_MSG_SUCCESS);
}

static void fact_types(void)
{
    mach_port_t clock = MACH_PORT_NULL;
    mach_port_t queue = queue_new();
    mach_port_t timer = mk_timer_create();
    CHECK(host_get_clock_service(mach_host_self(), SYSTEM_CLOCK, &clock) == KERN_SUCCESS);
    CHECK(object_of(queue) == (uint32_t)IPC_OTYPE_UNKNOWN);
    CHECK(object_of(timer) == IPC_OTYPE_TIMER);
    CHECK(object_of(clock) != (uint32_t)IPC_OTYPE_UNKNOWN);
    CHECK(object_of(mach_task_self()) != (uint32_t)IPC_OTYPE_UNKNOWN);
    CHECK(object_of(mach_host_self()) != (uint32_t)IPC_OTYPE_UNKNOWN);
    ws_port_release(clock);
    mk_timer_destroy(timer);
    ws_port_release(queue);
    queue_end(queue);
}

static void fact_turns(void)
{
    const mach_port_t self = mach_task_self();
    mach_port_t ports[3];
    mach_port_t set = MACH_PORT_NULL;
    CHECK(mach_port_allocate(self, MACH_PORT_RIGHT_PORT_SET, &set) == KERN_SUCCESS);
    for (int i = 0; i < 3; i++) {
        ports[i] = queue_new();
        CHECK(mach_port_insert_member(self, ports[i], set) == KERN_SUCCESS);
    }
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 4; k++)
            note(ports[i], i);
    }
    for (int round = 0; round < 4; round++) {
        uint32_t seen = 0;
        for (int i = 0; i < 3; i++) {
            CHECK(receive(set, 0) == MACH_MSG_SUCCESS);
            seen |= 1u << in.header.msgh_id;
        }
        CHECK(seen == 7); // each once
    }
    CHECK(receive(set, 0) == MACH_RCV_TIMED_OUT);
    for (int i = 0; i < 3; i++) {
        ws_port_release(ports[i]);
        queue_end(ports[i]);
    }
    CHECK(mach_port_mod_refs(self, set, MACH_PORT_RIGHT_PORT_SET, -1) == KERN_SUCCESS);
}

static void fact_large(void)
{
    static struct {
        mach_msg_header_t header;
        uint8_t bytes[400];
    } message;
    struct {
        mach_msg_header_t header;
        uint8_t bytes[128];
    } small;
    mach_port_t port = queue_new();
    message.header = (mach_msg_header_t){.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
                                         .msgh_size = sizeof message,
                                         .msgh_remote_port = port,
                                         .msgh_id = 5};
    CHECK(send(&message.header, 0) == MACH_MSG_SUCCESS);
    CHECK(mach_msg(&small.header,
                   WS_PORT_RECEIVE_OPTIONS | MACH_RCV_LARGE | MACH_RCV_LARGE_IDENTITY |
                       MACH_RCV_TIMEOUT,
                   0, sizeof small, port, 0, MACH_PORT_NULL) == MACH_RCV_TOO_LARGE);
    CHECK(small.header.msgh_local_port == port && small.header.msgh_size == sizeof message);
    CHECK(receive(port, 0) == MACH_MSG_SUCCESS && in.header.msgh_id == 5); // it is still there
    ws_port_release(port);
    queue_end(port);
}

static void fact_end(void)
{
    mach_port_t port = queue_new();
    CHECK(ws_port_watch_senders(port, port));
    note(port, 1);
    note(port, 2);
    ws_port_release(port);
    // The end is behind what was sent.
    CHECK(receive(port, 0) == MACH_MSG_SUCCESS && in.header.msgh_id == 1);
    struct ws_port_content content = ws_port_read(&in.header);
    CHECK(content.sender.pid == (uint32_t)getpid() && content.sender.version != 0);
    CHECK(content.sender.user == geteuid());
    CHECK(receive(port, 0) == MACH_MSG_SUCCESS && in.header.msgh_id == 2);
    CHECK(receive(port, 1000) == MACH_MSG_SUCCESS);
    CHECK(ws_port_read(&in.header).kind == WS_PORT_NO_SENDERS);
    queue_end(port);
}

static uint32_t references(mach_port_t name, mach_port_right_t right)
{
    mach_port_urefs_t count = 0;
    return mach_port_get_refs(mach_task_self(), name, right, &count) == KERN_SUCCESS ? count : 0;
}

static mach_msg_return_t send_right(mach_port_t port, mach_port_t right)
{
    ws_port_write(&out, port, "12345678", 8, right);
    return mach_msg(&out.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT | MACH_SEND_NOTIFY,
                    out.header.msgh_size, 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
}

static void fact_room(void)
{
    mach_port_t port = queue_new();
    mach_port_t own = receive_right();
    mach_port_limits_t limit = {.mpl_qlimit = 1};
    CHECK(mach_port_set_attributes(mach_task_self(), port, MACH_PORT_LIMITS_INFO,
                                   (mach_port_info_t)&limit,
                                   MACH_PORT_LIMITS_INFO_COUNT) == KERN_SUCCESS);
    CHECK(ws_port_watch_room(port, own));
    mach_port_t memory = queue_new(); // any right
    note(port, 1);
    CHECK(receive(own, 0) == MACH_RCV_TIMED_OUT);
    // What was not sent is back, with its right, and the port will tell of room.
    CHECK(send_right(port, memory) == MACH_SEND_TIMED_OUT);
    CHECK(((const struct ws_port_surface *)&out)->memory.name == memory);
    CHECK(references(memory, MACH_PORT_RIGHT_SEND) == 1);
    mach_msg_destroy(&out.header);
    CHECK(references(memory, MACH_PORT_RIGHT_SEND) == 0);
    queue_end(memory);
    CHECK(references(port, MACH_PORT_RIGHT_SEND) == 1);
    CHECK(receive(port, 0) == MACH_MSG_SUCCESS);
    CHECK(receive(own, 1000) == MACH_MSG_SUCCESS);
    CHECK(ws_port_read(&in.header).kind == WS_PORT_SEND_POSSIBLE);
    queue_end(own);
    ws_port_release(port);
    queue_end(port);
}

// A port that dies while its room is watched: here another task's, whose end is `there`.
static void fact_death(void)
{
    const mach_port_t self = mach_task_self();
    for (int read = 0; read < 2; read++) {
        // Both rights are in one name of this task, so the port's receive right is sent away and
        // dies with the message.
        mach_port_t port = queue_new();
        mach_port_t away = queue_new();
        mach_port_t own = receive_right();
        CHECK(ws_port_watch_room(port, own));
        struct ws_port_surface *with = (struct ws_port_surface *)&out;
        ws_port_write(&out, away, "12345678", 8, port);
        with->memory.disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
        CHECK(send(&out.header, 0) == MACH_MSG_SUCCESS);
        CHECK((type_of(port) & MACH_PORT_TYPE_ALL_RIGHTS) == MACH_PORT_TYPE_SEND);
        ws_port_release(away);
        queue_end(away);
        for (int i = 0; i < 500 && (type_of(port) & MACH_PORT_TYPE_DEAD_NAME) == 0; i++)
            usleep(2000);
        CHECK(references(port, MACH_PORT_RIGHT_DEAD_NAME) == 2); // ours, and the notification's
        if (read == 1) {
            CHECK(receive(own, 1000) == MACH_MSG_SUCCESS);
            CHECK(ws_port_read(&in.header).kind == WS_PORT_DEAD_NAME);
        }
        ws_port_forget(port);
        CHECK(type_of(port) == 0);
        CHECK(mach_port_mod_refs(self, own, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
    }
}

int facts_main(void)
{
    names_count();
    mach_host_self(); // its name stays
    const uint32_t before = names_count();
    fact_types();
    fact_turns();
    fact_large();
    fact_end();
    fact_room();
    fact_death();
    CHECK(names_count() == before);
    return failures != 0;
}
