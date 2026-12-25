/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Checks on the running kernel what Libraries/libxpc relies on, and what
 * the model in Tests/host/libxpc_behaviour/mach.c therefore does: whose identity
 * an audit trailer carries, when notifications come and what they look like, and
 * what becomes of names, large messages and messages that time out. It uses the
 * model's own <mach/mach.h>, so a wrong constant or layout there fails here.
 *
 * It starts as init, on Tests/boot/t0/start.S, prints a line per check and
 * exits 42, or 44 if a check failed.
 */

#include <mach/mach.h>
#include <mach/notify.h>

extern long t0_write(int fd, const void *buf, unsigned long len);
extern long t0_open(const char *path, int flags, int mode);
int t0_main(long *stack);

extern kern_return_t port_allocate(mach_port_t task, mach_port_right_t right, mach_port_t *name);
extern kern_return_t port_deallocate(mach_port_t task, mach_port_t name);
extern kern_return_t port_mod_refs(mach_port_t task, mach_port_t name, mach_port_right_t right,
                                   int delta);
extern kern_return_t port_insert_right(mach_port_t task, mach_port_t name, mach_port_t source,
                                       mach_msg_type_name_t type);
extern kern_return_t port_request_notification(mach_port_t task, mach_port_t name, mach_msg_id_t id,
                                               mach_port_mscount_t sync, mach_port_t notify,
                                               mach_msg_type_name_t type, mach_port_t *previous);
extern mach_port_t task_self(void);
extern kern_return_t port_construct(mach_port_t task, const void *options, uint64_t context,
                                    mach_port_t *name);
extern mach_msg_return_t message_trap(void *data, uint64_t options, uint64_t bits_and_send_size,
                                      uint64_t remote_and_local, uint64_t voucher_and_id,
                                      uint64_t descriptors_and_receive_name,
                                      uint64_t receive_size_and_priority, uint64_t timeout);

/* The kernel wants to be told whether the destination is itself or a queue. */
#define SEND_KOBJECT_CALL 0x200000000ull
#define SEND_MQ_CALL 0x400000000ull

/* mach_port_request_notification in osfmk/mach/mach_port.defs. */
#define REQUEST_NOTIFICATION_ID 3213

/* mach_port_options_t and its MPO_REPLY_PORT flag in osfmk/mach/port.h. */
struct port_options {
    uint32_t flags;
    uint32_t queue_limit;
    uint64_t reserved[2];
};
#define PORT_IS_REPLY_PORT 0x1000u

#define MESSAGE_ID 0x58504331
#define BUFFER 8192
#define DEFAULT_QUEUE_LIMIT 5

static _Alignas(8) unsigned char inbox[BUFFER];
static _Alignas(8) unsigned char large[BUFFER + 4096];
static unsigned char payload[5000];
static mach_port_t self;
static int failed;

static void put(const char *text)
{
    unsigned long length = 0;

    while (text[length] != '\0') {
        length++;
    }
    (void)t0_write(1, text, length);
}

static void check(int ok, const char *what)
{
    put(ok ? "machipc: ok " : "machipc: FAIL ");
    put(what);
    put("\n");
    failed += !ok;
}

static uint64_t pair(uint32_t low, uint32_t high)
{
    return (uint64_t)high << 32 | low;
}

/* mach_msg() as libsystem_kernel makes it, with the mach_msg2 trap: the kernel
 * ends a program that sends with the older one. */
static mach_msg_return_t message_to(uint64_t destination, void *data, mach_msg_option_t option,
                                    mach_msg_size_t send_size, mach_msg_size_t receive_size,
                                    mach_port_t receive_name, mach_msg_timeout_t timeout)
{
    const mach_msg_header_t *header = data;
    uint32_t descriptors = 0;

    if ((option & MACH_SEND_MSG) != 0 && (header->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
        descriptors = ((const mach_msg_body_t *)(const void *)(header + 1))->msgh_descriptor_count;
    }
    return message_trap(data, (uint64_t)option | destination, pair(header->msgh_bits, send_size),
                        pair(header->msgh_remote_port, header->msgh_local_port),
                        pair(header->msgh_voucher_port, (uint32_t)header->msgh_id),
                        pair(descriptors, receive_name), pair(receive_size, 0), timeout);
}

static mach_msg_return_t message(void *data, mach_msg_option_t option, mach_msg_size_t send_size,
                                 mach_msg_size_t receive_size, mach_port_t receive_name,
                                 mach_msg_timeout_t timeout)
{
    return message_to(SEND_MQ_CALL, data, option, send_size, receive_size, receive_name, timeout);
}

/*
 * Takes back a dead-name request. The trap refuses to: libsystem_kernel then
 * asks with a message to the task, and so does this. The reply has to go to a
 * port made as a reply port, as mig_get_reply_port() makes it: this program is
 * in the static trust cache, and the kernel ends a platform binary that names
 * any other kind.
 */
static mach_port_t disarm(mach_port_t name)
{
    /* Static, and so zeroed: there is no memset here. */
    static struct {
        mach_msg_header_t header;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t notify;
        unsigned char ndr[8];
        mach_port_name_t name;
        mach_msg_id_t id;
        mach_port_mscount_t sync;
        uint32_t room[16];
    } __attribute__((packed, aligned(8))) call;
    const mach_msg_size_t size = (mach_msg_size_t)offsetof(__typeof__(call), room);
    static const struct port_options options = {.flags = PORT_IS_REPLY_PORT};
    mach_port_t reply = MACH_PORT_NULL;

    if (port_construct(self, &options, 0, &reply) != KERN_SUCCESS) {
        return MACH_PORT_NULL;
    }

    call.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) |
                            MACH_MSGH_BITS_COMPLEX;
    call.header.msgh_size = size;
    call.header.msgh_remote_port = self;
    call.header.msgh_local_port = reply;
    call.header.msgh_id = REQUEST_NOTIFICATION_ID;
    call.body.msgh_descriptor_count = 1;
    call.notify.disposition = MACH_MSG_TYPE_MAKE_SEND_ONCE;
    call.notify.type = MACH_MSG_PORT_DESCRIPTOR;
    call.ndr[4] = 1;
    call.name = name;
    call.id = MACH_NOTIFY_DEAD_NAME;
    if (message_to(SEND_KOBJECT_CALL, &call, MACH_SEND_MSG | MACH_RCV_MSG, size, sizeof(call),
                   reply, 0) != MACH_MSG_SUCCESS ||
        call.header.msgh_id != REQUEST_NOTIFICATION_ID + 100 ||
        (call.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        return MACH_PORT_NULL;
    }
    return call.notify.name;
}

static mach_msg_header_t *received(void)
{
    return (mach_msg_header_t *)(void *)inbox;
}

static mach_msg_return_t receive(mach_port_t port)
{
    return message(inbox,
                   MACH_RCV_MSG | MACH_RCV_TIMEOUT |
                       MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |
                       MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),
                   0, BUFFER, port, 0);
}

static const mach_msg_audit_trailer_t *trailer(void)
{
    return (const mach_msg_audit_trailer_t *)(const void *)(inbox +
                                                            ((received()->msgh_size + 3u) & ~3u));
}

static int from_kernel(void)
{
    uint32_t bits = 0;

    for (int i = 0; i < 8; i++) {
        bits |= trailer()->msgh_audit.val[i];
    }
    return trailer()->msgh_trailer_size == sizeof(mach_msg_audit_trailer_t) && bits == 0;
}

static mach_port_t receive_right(void)
{
    mach_port_t name = MACH_PORT_NULL;

    check(port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &name) == KERN_SUCCESS, "allocate");
    return name;
}

static mach_msg_return_t send(mach_port_t to, mach_port_t reply, mach_msg_size_t size,
                              mach_msg_timeout_t timeout)
{
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)large;

    header->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND,
                                       reply != MACH_PORT_NULL ? MACH_MSG_TYPE_MAKE_SEND : 0u);
    header->msgh_size = size;
    header->msgh_remote_port = to;
    header->msgh_local_port = reply;
    header->msgh_voucher_port = MACH_PORT_NULL;
    header->msgh_id = MESSAGE_ID;
    return message(header, MACH_SEND_MSG | (timeout != 0 ? MACH_SEND_TIMEOUT : 0), size, 0, 0,
                   timeout);
}

static void check_identity(mach_port_t listener, mach_port_t client)
{
    const mach_msg_header_t *header = received();
    mach_port_t previous = 1;

    check(port_request_notification(self, client, MACH_NOTIFY_NO_SENDERS, 1, client,
                                    MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous) == KERN_SUCCESS &&
              previous == MACH_PORT_NULL,
          "arm no-senders on an inbox nobody has a right to yet");
    check(receive(client) == MACH_RCV_TIMED_OUT, "it does not fire early");
    large[sizeof(*header)] = 0xa5;
    check(send(listener, client, sizeof(*header) + 8, 0) == MACH_MSG_SUCCESS, "send");
    check(receive(listener) == MACH_MSG_SUCCESS && header->msgh_id == MESSAGE_ID &&
              header->msgh_size == sizeof(*header) + 8 && inbox[sizeof(*header)] == 0xa5,
          "receive");
    check(header->msgh_remote_port == client &&
              MACH_MSGH_BITS_REMOTE(header->msgh_bits) == MACH_MSG_TYPE_PORT_SEND,
          "the reply port arrives as a send right");
    check(trailer()->msgh_trailer_type == MACH_MSG_TRAILER_FORMAT_0 &&
              trailer()->msgh_trailer_size == sizeof(mach_msg_audit_trailer_t),
          "the audit trailer follows the message");
    check(trailer()->msgh_audit.val[1] == 0 && trailer()->msgh_audit.val[2] == 0 &&
              trailer()->msgh_audit.val[5] == 1 && !from_kernel(),
          "it says pid 1, root, and not the kernel");
    check(port_deallocate(self, client) == KERN_SUCCESS, "drop the only send right");
    check(receive(client) == MACH_MSG_SUCCESS && header->msgh_id == MACH_NOTIFY_NO_SENDERS &&
              from_kernel(),
          "no-senders comes, from the kernel");
}

static void check_dead_name(mach_port_t listener)
{
    const mach_msg_header_t *header = received();
    const mach_dead_name_notification_t *notice =
        (const mach_dead_name_notification_t *)(const void *)inbox;
    mach_port_t port = receive_right();
    mach_port_t previous = 1;

    check(port_insert_right(self, port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS,
          "make a send right");
    check(port_request_notification(self, port, MACH_NOTIFY_DEAD_NAME, 0, listener,
                                    MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous) == KERN_SUCCESS &&
              previous == MACH_PORT_NULL,
          "arm dead-name");
    previous = disarm(port);
    check(MACH_PORT_VALID(previous), "take it back");
    check(port_deallocate(self, previous) == KERN_SUCCESS &&
              receive(listener) == MACH_MSG_SUCCESS && header->msgh_id == MACH_NOTIFY_SEND_ONCE &&
              from_kernel(),
          "dropping what came back says send-once");
    check(port_request_notification(self, port, MACH_NOTIFY_DEAD_NAME, 0, listener,
                                    MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous) == KERN_SUCCESS,
          "arm it again");
    check(port_mod_refs(self, port, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS, "close the port");
    check(receive(listener) == MACH_MSG_SUCCESS && header->msgh_id == MACH_NOTIFY_DEAD_NAME &&
              notice->not_port == port && from_kernel(),
          "dead-name comes, from the kernel, and names the port");
    check(port_request_notification(self, port, MACH_NOTIFY_DEAD_NAME, 0, listener,
                                    MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous) != KERN_SUCCESS,
          "a dead name cannot be armed");
    check(receive(listener) == MACH_MSG_SUCCESS && header->msgh_id == MACH_NOTIFY_SEND_ONCE &&
              from_kernel(),
          "which says send-once too");
    check(send(port, 0, sizeof(*header), 0) == MACH_SEND_INVALID_DEST, "or sent to");
    check(receive_right() != port, "or given out again");
    check(port_deallocate(self, port) == KERN_SUCCESS &&
              port_deallocate(self, port) == KERN_SUCCESS &&
              port_deallocate(self, port) != KERN_SUCCESS,
          "it has our reference and the notice's");
}

static void check_shapes(mach_port_t listener, mach_port_t client)
{
    const mach_msg_header_t *header = received();
    mach_msg_header_t *out = (mach_msg_header_t *)(void *)large;
    struct {
        mach_msg_header_t header;
        mach_msg_body_t body;
        mach_msg_ool_descriptor_t memory;
        mach_msg_port_descriptor_t ports[2];
    } __attribute__((packed, aligned(4))) *shape = (void *)large;
    const unsigned char *bytes;

    check(send(listener, 0, sizeof(large), 0) == MACH_MSG_SUCCESS &&
              receive(listener) == MACH_RCV_TOO_LARGE && receive(listener) == MACH_RCV_TIMED_OUT,
          "a message over the buffer is dropped, once");

    for (unsigned int i = 0; i < sizeof(payload); i++) {
        payload[i] = (unsigned char)(i * 7);
    }
    for (unsigned int i = 0; i < sizeof(large); i++) {
        large[i] = 0;
    }
    shape->body.msgh_descriptor_count = 3;
    shape->memory.address = payload;
    shape->memory.size = sizeof(payload);
    shape->memory.copy = MACH_MSG_VIRTUAL_COPY;
    shape->memory.type = MACH_MSG_OOL_DESCRIPTOR;
    for (int i = 0; i < 2; i++) {
        shape->ports[i].name = listener;
        shape->ports[i].disposition = MACH_MSG_TYPE_COPY_SEND;
        shape->ports[i].type = MACH_MSG_PORT_DESCRIPTOR;
    }
    out->msgh_bits =
        MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND) | MACH_MSGH_BITS_COMPLEX;
    out->msgh_size = sizeof(*shape);
    out->msgh_remote_port = listener;
    out->msgh_local_port = client;
    out->msgh_id = MESSAGE_ID;
    check(message(out, MACH_SEND_MSG, sizeof(*shape), 0, 0, 0) == MACH_MSG_SUCCESS,
          "send memory and the same right twice");
    shape = (void *)inbox;
    if (receive(listener) != MACH_MSG_SUCCESS ||
        (header->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0 ||
        shape->body.msgh_descriptor_count != 3) {
        check(0, "receive them");
        return;
    }
    check(shape->memory.type == MACH_MSG_OOL_DESCRIPTOR && shape->memory.deallocate &&
              shape->memory.size == sizeof(payload),
          "the memory is the receiver's to free");
    bytes = shape->memory.address;
    for (unsigned int i = 0; i < sizeof(payload); i++) {
        if (bytes == 0 || bytes[i] != payload[i]) {
            bytes = 0;
        }
    }
    check(bytes != 0, "and holds the payload");
    check(shape->ports[0].name == listener && shape->ports[1].name == listener &&
              shape->ports[0].type == MACH_MSG_PORT_DESCRIPTOR &&
              shape->ports[1].disposition == MACH_MSG_TYPE_PORT_SEND,
          "both rights arrive as send rights, under one name");
    check(port_mod_refs(self, listener, MACH_PORT_RIGHT_SEND, -2) == KERN_SUCCESS,
          "with a reference each");
}

static void check_timeout(void)
{
    const mach_msg_header_t *header = (const mach_msg_header_t *)(const void *)large;
    mach_port_t port = receive_right();
    int sent = 0;

    check(port_insert_right(self, port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS,
          "make a send right");
    while (sent < DEFAULT_QUEUE_LIMIT && send(port, 0, sizeof(*header), 10) == MACH_MSG_SUCCESS) {
        sent++;
    }
    check(sent == DEFAULT_QUEUE_LIMIT, "fill the queue");
    check(send(port, 0, sizeof(*header), 10) == MACH_SEND_TIMED_OUT, "the next send times out");
    check(header->msgh_remote_port == port &&
              MACH_MSGH_BITS_REMOTE(header->msgh_bits) == MACH_MSG_TYPE_PORT_SEND,
          "and the message comes back with a right of its own");
    check(port_mod_refs(self, port, MACH_PORT_RIGHT_SEND, -2) == KERN_SUCCESS,
          "which has to be dropped");
}

int t0_main(long *stack)
{
    mach_port_t listener;
    mach_port_t client;

    (void)stack;
    for (int i = 0; i < 3; i++) {
        if (t0_open("/dev/console", 2, 0) != i) {
            return 43;
        }
    }
    self = task_self();
    listener = receive_right();
    client = receive_right();
    check(port_insert_right(self, listener, listener, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS,
          "make a send right");
    check_identity(listener, client);
    check_dead_name(listener);
    check_shapes(listener, client);
    check_timeout();
    put(failed == 0 ? "machipc: all checks passed\n" : "machipc: checks failed\n");
    put("machipc: done\n");
    return failed == 0 ? 42 : 44;
}
