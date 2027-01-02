// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "programs.h"

#include <mach/notify.h>
#include <mach_debug/ipc_info.h>
#include <string.h>
#include <sys/stat.h>

#include "memory.h"

#define QUEUE 8u              // questions of a program that wait in the kernel
#define STRANGERS_MOST 64u    // programs that are not heard, so that there is room for the others
#define FIRST_PERSON 500u     // numbers of users below are the system's own accounts
#define CARD_KEYS HUB_DEVICES // that a page is kept for

// The places in an audit token. bsm/libbsm.h has functions for them in a library of its own.
enum { TOKEN_USER = 1, TOKEN_PID = 5, TOKEN_PID_VERSION = 7 };

struct sender {
    uint32_t user;
    uint32_t pid; // 0: the kernel
    uint32_t version;
};

struct program {
    mach_port_t port; // where it asks, MACH_PORT_NULL: there is none
    mach_port_t notices;
    struct sender who;
    bool missed; // its queue was full, and the kernel will say when it is not
};

static struct control *control;
static mach_port_t all;
static struct program programs[HUB_CLIENTS]; // by the number that the control gave
static struct {
    uint32_t key;
    struct audio_clock_page *page;
} pages[CARD_KEYS];
static uint32_t at_screen; // the user

// ---- who

static struct sender sender_of(const mach_msg_header_t *message)
{
    const mach_msg_audit_trailer_t *trailer =
        (const mach_msg_audit_trailer_t *)((const uint8_t *)message +
                                           round_msg(message->msgh_size));
    return (struct sender){trailer->msgh_audit.val[TOKEN_USER], trailer->msgh_audit.val[TOKEN_PID],
                           trailer->msgh_audit.val[TOKEN_PID_VERSION]};
}

// The user at the screen owns /dev/console, from login to logout.
static uint32_t user_at_screen(void)
{
    struct stat console;
    return stat("/dev/console", &console) == 0 ? console.st_uid : 0;
}

static bool is_heard(uint32_t user)
{
    return user < FIRST_PERSON || user == at_screen;
}

void programs_look(void)
{
    const uint32_t user = user_at_screen();
    if (user == at_screen) {
        return;
    }
    at_screen = user;
    for (uint32_t i = 0; i < HUB_CLIENTS; i++) {
        if (programs[i].port != MACH_PORT_NULL) {
            control_trust(control, i, is_heard(programs[i].who.user));
        }
    }
}

// ---- rights

static bool watch(mach_port_t port, mach_msg_id_t what, mach_port_t notify)
{
    mach_port_t before = MACH_PORT_NULL;
    if (mach_port_request_notification(mach_task_self(), port, what, 0, notify,
                                       MACH_MSG_TYPE_MAKE_SEND_ONCE, &before) != KERN_SUCCESS) {
        return false;
    }
    if (MACH_PORT_VALID(before)) {
        mach_port_deallocate(mach_task_self(), before);
    }
    return true;
}

// Whether that is a right to a plain queue of somebody else that we do not have yet. The kernel
// ends a program that sends to an object of its own by mistake.
static bool is_queue(mach_port_t port)
{
    mach_port_type_t type = 0;
    mach_port_urefs_t rights = 0;
    natural_t object = IPC_OTYPE_NONE;
    mach_vm_address_t address = 0;
    return MACH_PORT_VALID(port) && mach_port_type(mach_task_self(), port, &type) == KERN_SUCCESS &&
           (type & MACH_PORT_TYPE_ALL_RIGHTS) == MACH_PORT_TYPE_SEND &&
           mach_port_get_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, &rights) ==
               KERN_SUCCESS &&
           rights == 1 &&
           mach_port_kobject(mach_task_self(), port, &object, &address) == KERN_SUCCESS &&
           object == (natural_t)IPC_OTYPE_UNKNOWN;
}

// Ends a right that was watched, with every reference to it: one that died has one more for its
// notification, whether that was read or not.
static void forget(mach_port_t port)
{
    mach_port_urefs_t references = 0;
    watch(port, MACH_NOTIFY_SEND_POSSIBLE, MACH_PORT_NULL);
    if (mach_port_get_refs(mach_task_self(), port, MACH_PORT_RIGHT_DEAD_NAME, &references) ==
            KERN_SUCCESS &&
        references > 0) {
        mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_DEAD_NAME,
                           -(mach_port_delta_t)references);
    }
    else {
        audio_port_release(port);
    }
}

// ---- answers

// The right to answer, which can be used once. Whoever can make one receives there, so it is
// never an object of the kernel. Null when the question has none.
static mach_port_t take_reply(mach_msg_header_t *message)
{
    if (MACH_MSGH_BITS_REMOTE(message->msgh_bits) != MACH_MSG_TYPE_PORT_SEND_ONCE) {
        return MACH_PORT_NULL;
    }
    const mach_port_t reply = message->msgh_remote_port;
    message->msgh_remote_port = MACH_PORT_NULL;
    return reply;
}

// Never waits: a right to answer once always has room.
static void send(mach_msg_header_t *answer)
{
    if (mach_msg(answer, MACH_SEND_MSG | MACH_SEND_TIMEOUT, answer->msgh_size, 0, MACH_PORT_NULL, 0,
                 MACH_PORT_NULL) != MACH_MSG_SUCCESS) {
        mach_msg_destroy(answer);
    }
}

// ---- a program comes and goes

static mach_port_t make_port(void)
{
    mach_port_options_t options = {.flags = MPO_QLIMIT | MPO_INSERT_SEND_RIGHT,
                                   .mpl = {.mpl_qlimit = QUEUE}};
    mach_port_t port = MACH_PORT_NULL;
    return mach_port_construct(mach_task_self(), &options, 0, &port) == KERN_SUCCESS
               ? port
               : MACH_PORT_NULL;
}

// Takes `notices` over when it returns true.
static bool join(const struct sender *who, mach_port_t notices, mach_port_t *port)
{
    uint32_t strangers = 0;
    for (uint32_t i = 0; i < HUB_CLIENTS; i++) {
        const struct program *one = &programs[i];
        if (one->port != MACH_PORT_NULL) {
            if (one->who.pid == who->pid && one->who.version == who->version) {
                return false; // one connection is enough
            }
            strangers += !is_heard(one->who.user);
        }
    }
    const bool heard = is_heard(who->user);
    if ((!heard && strangers >= STRANGERS_MOST) || (*port = make_port()) == MACH_PORT_NULL) {
        return false;
    }
    uint32_t client = HUB_CLIENTS;
    if (mach_port_insert_member(mach_task_self(), *port, all) == KERN_SUCCESS &&
        watch(*port, MACH_NOTIFY_NO_SENDERS, *port) &&
        watch(notices, MACH_NOTIFY_SEND_POSSIBLE, *port)) {
        client = control_join(control, (int32_t)who->pid, heard);
    }
    if (client >= HUB_CLIENTS) {
        watch(notices, MACH_NOTIFY_SEND_POSSIBLE, MACH_PORT_NULL);
        mach_port_destruct(mach_task_self(), *port, -1, 0);
        *port = MACH_PORT_NULL;
        return false;
    }
    programs[client] = (struct program){*port, notices, *who, false};
    return true;
}

static void leave(uint32_t client)
{
    const struct program gone = programs[client];
    programs[client] = (struct program){.port = MACH_PORT_NULL}; // it is not told anything now
    control_leave(control, client);
    // First this one: then no notification about the other can come any more.
    mach_port_destruct(mach_task_self(), gone.port, 0, 0);
    forget(gone.notices);
}

void programs_connect(mach_msg_header_t *message)
{
    struct audio_port_connect *connect = (struct audio_port_connect *)message;
    const struct sender who = sender_of(message);
    if (who.pid == 0 || !audio_port_is(message, AUDIO_PORT_CONNECT, sizeof *connect, 1)) {
        return;
    }
    const mach_port_t reply = take_reply(message);
    if (reply == MACH_PORT_NULL) {
        return;
    }
    mach_port_t port = MACH_PORT_NULL;
    if (connect->version == AUDIO_PORT_VERSION && is_queue(connect->notices.name) &&
        join(&who, connect->notices.name, &port)) {
        connect->notices.name = MACH_PORT_NULL;
    }
    struct audio_port_accept accept = {
        .header = audio_port_header(reply, MACH_MSG_TYPE_MOVE_SEND_ONCE, sizeof accept,
                                    AUDIO_PORT_ACCEPT),
        .body = {1},
        .connection = audio_port_right(port, MACH_MSG_TYPE_MOVE_SEND)};
    accept.header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
    // When nobody takes it, the right in it ends, and the kernel says that the program is gone.
    send(&accept.header);
}

// ---- what it says

static void answer_question(uint32_t client, const mach_msg_header_t *message, mach_port_t reply)
{
    static union audio_port_buffer answer;
    const size_t size =
        control_answer(control, client, message + 1, message->msgh_size - sizeof *message,
                       answer.bytes + sizeof answer.header);
    answer.header = audio_port_header(reply, MACH_MSG_TYPE_MOVE_SEND_ONCE,
                                      sizeof answer.header + size, AUDIO_PORT_ANSWER);
    send(&answer.header);
}

static const struct audio_clock_page *page_of(uint32_t key)
{
    for (uint32_t i = 0; i < CARD_KEYS; i++) {
        if (pages[i].page != NULL && pages[i].key == key) {
            return pages[i].page;
        }
    }
    return NULL;
}

static void answer_map(uint32_t client, const mach_msg_header_t *message, mach_port_t reply)
{
    const struct audio_port_map *map = (const struct audio_port_map *)message;
    uint32_t key = 0;
    void *ring = NULL;
    size_t size = 0;
    mach_port_t ring_right = MACH_PORT_NULL, page_right = MACH_PORT_NULL;
    if (control_shared(control, client, map->device, &key, &ring, &size)) {
        ring_right = memory_right(ring);
        page_right = memory_right(page_of(key));
    }
    struct audio_port_mapped mapped = {
        .header = audio_port_header(reply, MACH_MSG_TYPE_MOVE_SEND_ONCE, sizeof mapped,
                                    AUDIO_PORT_MAPPED),
        .body = {2},
        .ring = audio_port_right(ring_right, MACH_MSG_TYPE_COPY_SEND),
        .page = audio_port_right(page_right, MACH_MSG_TYPE_COPY_SEND),
        .ring_size = size};
    mapped.header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
    send(&mapped.header);
}

static bool send_notice(struct program *program, const void *bytes, size_t size)
{
    static union audio_port_buffer notice;
    notice.header = audio_port_header(program->notices, MACH_MSG_TYPE_COPY_SEND,
                                      sizeof notice.header + size, AUDIO_PORT_NOTICE);
    memcpy(notice.bytes + sizeof notice.header, bytes, size);
    const mach_msg_return_t result =
        mach_msg(&notice.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT | MACH_SEND_NOTIFY,
                 notice.header.msgh_size, 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
    if (result != MACH_MSG_SUCCESS) {
        mach_msg_destroy(&notice.header); // the right that was copied
    }
    return result == MACH_MSG_SUCCESS;
}

void programs_tell(void *context, uint32_t client, const void *message, size_t size)
{
    (void)context;
    struct program *program = &programs[client];
    // One that is gone is not told, and the kernel says so elsewhere.
    if (program->port != MACH_PORT_NULL && !program->missed) {
        program->missed = !send_notice(program, message, size);
    }
}

// What the kernel says about a program. False when the program is gone.
static bool hear_kernel(struct program *program, const mach_msg_header_t *message)
{
    if (message->msgh_id != MACH_NOTIFY_SEND_POSSIBLE) {
        return message->msgh_id != MACH_NOTIFY_NO_SENDERS &&
               message->msgh_id != MACH_NOTIFY_DEAD_NAME;
    }
    if (!watch(program->notices, MACH_NOTIFY_SEND_POSSIBLE, program->port)) {
        return false;
    }
    if (program->missed) {
        // A notice without a list: ask for everything again.
        const struct audio_message head = {.kind = AUDIO_MESSAGE_NOTICE};
        uint8_t bytes[sizeof head];
        const size_t size = audio_message_write(bytes, &head, NULL, NULL);
        program->missed = !send_notice(program, bytes, size);
    }
    return true;
}

bool programs_message(mach_msg_header_t *message)
{
    uint32_t client = 0;
    while (client < HUB_CLIENTS && programs[client].port != message->msgh_local_port) {
        client++;
    }
    if (client == HUB_CLIENTS) {
        return false;
    }
    struct program *program = &programs[client];
    const struct sender who = sender_of(message);
    if (who.pid == 0) {
        if (!hear_kernel(program, message)) {
            leave(client);
        }
        return true;
    }
    // Nobody else asks in the name of this program. It gets no answer then, and hears that.
    if (who.pid != program->who.pid || who.version != program->who.version) {
        return true;
    }
    const bool question = message->msgh_id == AUDIO_PORT_QUESTION &&
                          (message->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0;
    if (question || audio_port_is(message, AUDIO_PORT_MAP, sizeof(struct audio_port_map), 0)) {
        const mach_port_t reply = take_reply(message);
        if (reply != MACH_PORT_NULL) {
            (question ? answer_question : answer_map)(client, message, reply);
        }
    }
    return true;
}

// ---- memory

void *programs_share(void *context, uint32_t client, uint32_t card, size_t size)
{
    (void)context;
    (void)client;
    (void)card;
    return memory_make(size, true);
}

void programs_unshare(void *context, uint32_t client, uint32_t card, void *memory, size_t size)
{
    (void)context;
    (void)client;
    (void)card;
    (void)size;
    memory_end(memory);
}

struct audio_clock_page *programs_page(void *context, uint32_t card)
{
    (void)context;
    for (uint32_t i = 0; i < CARD_KEYS; i++) {
        if (pages[i].page == NULL) {
            pages[i].key = card;
            return pages[i].page = memory_make(sizeof *pages[i].page, false);
        }
    }
    return NULL;
}

void programs_unpage(void *context, uint32_t card, struct audio_clock_page *page)
{
    (void)context;
    (void)card;
    for (uint32_t i = 0; i < CARD_KEYS; i++) {
        if (pages[i].page == page) {
            pages[i].page = NULL;
        }
    }
    memory_end(page);
}

void programs_begin(struct control *with, mach_port_t set)
{
    control = with;
    all = set;
    at_screen = user_at_screen();
}
