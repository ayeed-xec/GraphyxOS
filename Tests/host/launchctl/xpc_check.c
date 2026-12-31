/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchctl over the real libxpc: a request goes to the bootstrap port and its reply
 * comes back through the model of Mach ports, and replies whose bytes were changed.
 */

#include "launchctl.h"
#include "message.h"
#include "model.h"
#include "output.h"
#include "transport.h"
#include "xpc_values.h"

#include <errno.h>
#include <mach/mach_init.h>
#include <stdio.h>
#include <xpc/private.h>

#define LARGE (1024u * 1024u)

static int checks;
static int failures;

/* The model reports with this too. */
void check(bool ok, const char *what);

void check(bool ok, const char *what)
{
    checks++;
    if (!ok) {
        failures++;
        printf("failed: %s\n", what);
    }
}

struct server {
    mach_port_t port;
    int answers; /* the request after these is dropped */
};

/* launchd's end: it answers with the request itself, a version and no error. */
static void *serve(void *argument)
{
    struct server *server = argument;
    size_t capacity = LARGE + 65536 + 4096;
    unsigned char *buffer = malloc(capacity);
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;

    for (int i = 0; i <= server->answers; i++) {
        struct xpc_received received;
        struct xpc_serialized serialized;
        xpc_object_t request;
        mach_msg_header_t *reply;

        if (mach_msg(header, XPC_RECEIVE_OPTIONS, 0, (mach_msg_size_t)capacity, server->port, 5000,
                     MACH_PORT_NULL) != MACH_MSG_SUCCESS) {
            check(false, "a request comes");
            break;
        }
        check((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0, "all of it is in the message");
        if (i == server->answers) {
            mach_msg_destroy(header);
            break;
        }
        check(xpc_message_parse(header, buffer, &received), "it is a message of libxpc");
        request = xpc_deserialize(received.payload + sizeof(received.wire),
                                  received.wire.body_length, received.ports, received.port_count);
        check(request != NULL && xpc_dictionary_get_uint64(request, "version") == 1,
              "with a version");
        xpc_dictionary_set_int64(request, "error", 0);
        (void)xpc_serialize(request, 0, XPC_MSG_FLAG_REPLY, &serialized);
        reply = (mach_msg_header_t *)(void *)xpc_message_build(
            header->msgh_remote_port, MACH_PORT_NULL, MACH_PORT_NULL, &serialized, 0);
        reply->msgh_bits = (reply->msgh_bits & ~0x1fu) | MACH_MSG_TYPE_MOVE_SEND_ONCE;
        check(mach_msg(reply, MACH_SEND_MSG, reply->msgh_size, 0, MACH_PORT_NULL, 0,
                       MACH_PORT_NULL) == MACH_MSG_SUCCESS,
              "the answer goes out");
        header->msgh_remote_port = MACH_PORT_NULL;
        free(reply);
        xpc_serialized_dispose(&serialized);
        xpc_release(request);
        mach_msg_destroy(header);
    }
    free(buffer);
    return NULL;
}

static void test_transport(void)
{
    struct server server = {.answers = 2};
    int client = task_create(501, 501, 20);
    int daemon = task_create(1, 0, 0);
    char *large = calloc(1, LARGE);
    struct value *request = value_new(VALUE_DICTIONARY);
    struct value *reply = NULL;
    const struct value *data;
    pthread_t thread;
    int64_t number = 1;
    bool boolean = false;
    int names;

    task_enter(daemon);
    check(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &server.port) ==
              KERN_SUCCESS,
          "launchd has a port");
    check(mach_port_insert_right(mach_task_self(), server.port, server.port,
                                 MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS,
          "and a right to send to it");
    bootstrap_port = task_copy_send(daemon, server.port, client);
    task_thread_create(&thread, NULL, serve, &server);

    task_enter(client);
    names = task_names(client);
    value_add_uint64(request, "version", 1);
    value_add_string(request, "op", "print");
    value_add_int64(request, "signal", -3);
    value_add_bool(request, "kill", true);
    check(transport_send(NULL, request, &reply) == 0, "a small request");
    check(value_get_int64(reply, "error", &number) && number == 0 &&
              value_get_int64(reply, "signal", &number) && number == -3 &&
              value_get_bool(reply, "kill", &boolean) && boolean &&
              strcmp(value_get_string(reply, "op"), "print") == 0,
          "comes back as it was");
    value_free(reply);
    value_add(request, "plist", value_bytes(VALUE_DATA, large, LARGE));
    check(transport_send(NULL, request, &reply) == 0, "one of 1 MB");
    data = value_get_typed(reply, "plist", VALUE_DATA);
    check(data != NULL && data->u.data.length == LARGE, "too");
    value_free(reply);
    check(transport_send(NULL, request, &reply) == EPIPE && reply == NULL,
          "a request that launchd drops is an error, and no wait without end");
    check(task_names(client) == names, "no right is left over");
    pthread_join(thread, NULL);
    value_free(request);
    free(large);
}

static void test_label(void)
{
    static const char good[] = "<plist><dict><key>Label</key><string>a</string></dict></plist>";
    static const char number[] = "<plist><dict><key>Label</key><integer>1</integer></dict></plist>";
    static const char none[] = "<plist><array/></plist>";
    char label[LABEL_MAX];
    char text[1024];

    check(xpc_plist_label(good, sizeof(good) - 1, label) == 0 && strcmp(label, "a") == 0,
          "the label of a property list");
    check(xpc_plist_label(number, sizeof(number) - 1, label) == EINVAL, "which is a string");
    check(xpc_plist_label(none, sizeof(none) - 1, label) == EINVAL, "in a dictionary");
    check(xpc_plist_label("", 0, label) == EINVAL, "and not in an empty file");
    for (int length = LABEL_MAX - 1; length <= LABEL_MAX; length++) {
        int size = snprintf(text, sizeof(text),
                            "<plist><dict><key>Label</key><string>%0*d</string></dict></plist>",
                            length, 0);

        check(xpc_plist_label(text, (size_t)size, label) == (length < LABEL_MAX ? 0 : EINVAL),
              "and not too long");
    }
}

/* ---- changed replies ---- */

static uint64_t random_state = 0x2545f4914f6cdd1du;

static uint32_t random_next(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t)(random_state >> 16);
}

static struct xpc_serialized seed;
static long understood;

static int changed_send(void *ctx, const struct value *request, struct value **reply)
{
    size_t length = seed.length - sizeof(struct xpc_wire_header);
    unsigned char *bytes = malloc(length);
    xpc_object_t object;

    (void)ctx;
    (void)request;
    memcpy(bytes, seed.data + sizeof(struct xpc_wire_header), length);
    for (uint32_t i = random_next() % 4; i > 0; i--) {
        bytes[random_next() % length] = (unsigned char)random_next();
    }
    object = xpc_deserialize(bytes, length, NULL, 0);
    free(bytes);
    *reply = NULL;
    if (object == NULL) {
        return EBADMSG;
    }
    understood++;
    *reply = value_from_xpc(object);
    xpc_release(object);
    return *reply != NULL ? 0 : ENOMEM;
}

static const char *no_error_text(void *ctx, enum error_domain domain, int32_t code)
{
    (void)ctx;
    (void)domain;
    (void)code;
    return NULL;
}

static xpc_object_t seed_reply(void)
{
    static const uint8_t uuid[16] = {1};
    xpc_object_t reply = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t service = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t domain = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t services = xpc_array_create_empty();
    xpc_object_t deep = xpc_array_create_empty();

    xpc_dictionary_set_string(service, "label", "com.example.a");
    xpc_dictionary_set_int64(service, "pid", 12);
    xpc_dictionary_set_double(service, "double", 0.5);
    xpc_dictionary_set_uuid(service, "uuid", uuid);
    xpc_dictionary_set_data(service, "data", uuid, sizeof(uuid));
    xpc_array_append_value(services, service);
    for (int i = 0; i < VALUE_DEPTH_MAX + 8; i++) {
        xpc_object_t outer = xpc_array_create_empty();

        xpc_array_append_value(outer, deep);
        xpc_release(deep);
        deep = outer;
    }
    xpc_dictionary_set_value(service, "deep", deep);
    xpc_dictionary_set_value(domain, "services", services);
    xpc_dictionary_set_uint64(reply, "version", 1);
    xpc_dictionary_set_int64(reply, "error", 0);
    xpc_dictionary_set_value(reply, "service", service);
    xpc_dictionary_set_value(reply, "domain", domain);
    xpc_dictionary_set_value(reply, "services", services);
    xpc_release(deep);
    xpc_release(service);
    xpc_release(domain);
    xpc_release(services);
    return reply;
}

static void test_changed_replies(void)
{
    static const char *const commands[][2] = {
        {"print", "system/a"}, {"print", "system"}, {"list", NULL}, {"list", "a"}};
    static const struct system platform = {.send = changed_send, .system_error = no_error_text};
    const char *rounds = getenv("FUZZ_ROUNDS");
    long count = rounds != NULL ? atol(rounds) : 20000;
    xpc_object_t object = seed_reply();
    int good = 0;

    check(xpc_serialize(object, 0, XPC_MSG_FLAG_REPLY, &seed), "the seed is a message");
    for (long i = 0; i < count; i++) {
        const char *const *command = commands[i % 4];
        char *argv[] = {(char *)(uintptr_t) "launchctl", (char *)(uintptr_t)command[0],
                        (char *)(uintptr_t)command[1]};
        struct context c = {.platform = &platform, .euid = 501, .root = ""};
        char *texts[2] = {NULL, NULL};
        size_t lengths[2];
        int status;

        c.out = open_memstream(&texts[0], &lengths[0]);
        c.err = open_memstream(&texts[1], &lengths[1]);
        status = launchctl_run(&c, command[1] != NULL ? 3 : 2, argv);
        fclose(c.out);
        fclose(c.err);
        good += status == 0;
        if ((status != 0 && lengths[1] == 0) || memchr(texts[0], 0x1b, lengths[0]) != NULL) {
            check(false, "no failure in silence, and no escape");
        }
        free(texts[0]);
        free(texts[1]);
    }
    check(good > count / 8 && understood < count, "some replies are good and some are not");
    xpc_serialized_dispose(&seed);
    xpc_release(object);
}

int main(void)
{
    test_transport();
    test_label();
    test_changed_replies();
    printf("launchctl xpc: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
