// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The fuzz target for what powerd does with messages. The input is a list of steps: three programs
// send Mach messages and XPC messages, answer questions, and end; the kernel changes the power
// state; time passes. At the end all programs are gone, and nothing of them may be left.

#include <stdlib.h>
#include <string.h>

#include "model.h"
#include "powerd.h"

int vm_deallocate(uint32_t, uintptr_t, size_t);

static const uint8_t *at, *end;

static uint8_t byte(void)
{
    return at < end ? *at++ : 0;
}

// Numbers that powerd knows as assertions, sources, connections, selectors or flags, and others.
static uint32_t given[8];
static unsigned given_count;
static void keep(uint32_t number)
{
    given[given_count++ % 8] = number;
}
static int number(void)
{
    static const uint32_t edges[] = {0x7fffffff, 0x80000000, 0xffffffff, 0x10000, 100000, 1000};
    const uint8_t which = byte();
    uint32_t value = 0;

    if (which < 64)
        return which;
    if (which < 192)
        return (int)given[which % 8];
    if (which < 224)
        return (int)edges[which % 6];
    for (int i = 0; i < 4; i++)
        value = value << 8 | byte();
    return (int)value;
}

static struct program {
    int pid;
    uint32_t user;
    void *connection;
} programs[] = {{501, 0, NULL}, {502, 1001, NULL}, {503, 1002, NULL}, {504, 1002, NULL}};
enum { PROGRAMS = sizeof(programs) / sizeof(*programs) };

// The bytes of a list, after their count.
static const uint8_t *piece(size_t *size)
{
    const uint8_t *from;

    *size = byte();
    from = at;
    if (*size > (size_t)(end - at))
        *size = (size_t)(end - at);
    at += *size;
    return from;
}

static void name(char text[NAME_SIZE])
{
    static const char *const known[] = {"PreventUserIdleSystemSleep", "ApplePushServiceTask", "x"};
    size_t size;
    const uint8_t *from = piece(&size);

    memset(text, 0, NAME_SIZE);
    if (size == 1)
        strcpy(text, known[from[0] % 3]);
    else
        memcpy(text, from, size);
}

// A reply takes the memory that comes back with it.
static void give_back(int result, uintptr_t memory, uint32_t size)
{
    if (result == 0 && memory != 0)
        vm_deallocate(0, memory, size);
}

static void mach_message(void *context)
{
    const struct program *from = context;
    const uint32_t user = from->user;
    const caller who = {{user, user, user, user, user, (uint32_t)from->pid}};
    const uint8_t which = byte() % 36;
    const int a = number();
    const int b = number();
    uintptr_t in = 0, out = 0, more = 0;
    uint32_t in_size = 0, out_size = 0, more_size = 0;
    int result = 0, id = 0, x = 0, y = 0, z = 0, code = 0;
    uint32_t word = (uint32_t)a;
    char text[NAME_SIZE];
    switch (which) {
    case 2:
    case 3:
    case 4:
    case 7:
    case 8:
    case 10:
    case 11:
    case 12:
    case 13:
    case 18:
    case 20:
    case 35: {
        size_t size;
        const uint8_t *bytes = piece(&size);
        in = model_memory(bytes, size);
        in_size = (uint32_t)size;
        break;
    }
    case 15:
    case 31:
    case 32:
        name(text);
        break;
    default:
        break;
    }
    switch (which) {
    case 0:
        result = _io_pm_get_value_int(1, who, a, &x);
        break;
    case 1:
        result = _io_pm_set_value_int(1, who, a, b, &code);
        break;
    case 2:
        result = _io_pm_force_active_settings(1, who, in, in_size, &code);
        break;
    case 3:
        result = _io_pm_schedule_power_event(1, who, in, in_size, a, &code);
        break;
    case 4:
        result = _io_pm_schedule_repeat_event(1, who, in, in_size, a, &code);
        break;
    case 5:
        result = _io_pm_cancel_repeat_events(1, who, &code);
        break;
    case 6:
        result = _io_pm_last_wake_time(1, &out, &out_size, &more, &more_size, &code);
        break;
    case 7:
        result = _io_pm_assertion_create(1, who, in, in_size, &id, &x, &y, &code);
        keep((uint32_t)id);
        break;
    case 8:
        result = _io_pm_assertion_set_properties(1, who, a, in, in_size, &x, &y, &z, &code);
        break;
    case 9:
        result = _io_pm_assertion_retain_release(1, who, a, b, &x, &y, &z, &code);
        break;
    case 10:
        result = _io_pm_assertion_copy_details(1, who, a, b, in, in_size, &out, &out_size, &code);
        break;
    case 11:
        result = _io_pm_declare_system_active(1, who, &x, in, in_size, &id, &code);
        keep((uint32_t)id);
        break;
    case 12:
        result = _io_pm_declare_user_active(1, who, a, in, in_size, &id, &x, &code);
        keep((uint32_t)id);
        break;
    case 13:
        result = _io_pm_declare_network_client_active(1, who, in, in_size, &id, &x, &code);
        keep((uint32_t)id);
        break;
    case 14:
        result = _io_pm_get_uuid(1, a, text, &code);
        break;
    case 15:
        result = _io_pm_connection_create(1, who, text, a, &word, &code);
        keep(word);
        break;
    case 16:
        result = _io_pm_connection_schedule_notification(1, who, (uint32_t)a, 0x5003, b & 1, &code);
        break;
    case 17:
        result = _io_pm_connection_release(1, (uint32_t)a, &code, who);
        break;
    case 18:
        result = _io_pm_connection_acknowledge_event(1, who, (uint32_t)a, b, in, in_size, &code);
        break;
    case 19:
        result = _io_ps_new_pspowersource(1, who, &id, &code);
        keep((uint32_t)id);
        break;
    case 20:
        result = _io_ps_update_pspowersource(1, who, a, in, in_size, &code);
        break;
    case 21:
        result = _io_ps_release_pspowersource(1, who, a);
        break;
    case 22:
        result = _io_ps_copy_powersources_info(1, who, a, &out, &out_size, &code);
        break;
    case 23:
        result = _io_pm_hid_event_report_activity(1, who, a, &x);
        break;
    case 24:
        result = _io_pm_hid_event_copy_history(1, &out, &out_size, &code);
        break;
    case 25:
        result = _io_pm_set_debug_flags(1, who, (uint32_t)a, (uint32_t)b, &word, &code);
        break;
    case 26:
        result = _io_pm_set_bt_wake_interval(1, who, (uint32_t)a, &word, &code);
        break;
    case 27:
        result = _io_pm_set_dw_linger_interval(1, who, (uint32_t)a, &code);
        break;
    case 28:
        result = _io_pm_change_sa_assertion_behavior(1, who, (uint32_t)a, &word, &code);
        break;
    case 29:
        result = _io_pm_set_sleepservice_wake_time_cap(1, who, a, &code);
        break;
    case 30:
        result = _io_pm_get_capability_bits(1, who, &word, &code);
        break;
    case 31:
        result = _io_pm_ctl_assertion_type(1, who, text, a, &code);
        break;
    case 32:
        result = _io_pm_assertion_notify(1, who, text, a, &code);
        break;
    case 33:
        result = _io_pm_assertion_activity_log(1, who, &out, &out_size, &word, &more_size, &code);
        break;
    case 34:
        result = _io_pm_assertion_activity_aggregate(1, who, &out, &out_size, &code);
        break;
    default:
        result = _io_pm_set_exception_limits(1, who, in, in_size, &code);
        break;
    }
    // The server destroys a message that its function refuses, with the memory in it.
    if (result != 0 && in != 0)
        vm_deallocate(0, in, in_size);
    give_back(result, out, out_size);
    if (model_memory_live() != 0)
        model_stop(result != 0 ? "memory of an answer that is not sent"
                               : "the memory of a message is not given back");
}

static void xpc_message(struct program *from)
{
    static const char *const messages[] = {
        "assertionCreate",
        "assertionRelease",
        "assertionProperties",
        "assertionSetState",
        "assertionActivityLog",
        "assertionInitialConnection",
        "assertionFeatureSupported",
        "assertionCopyActivityUpdate",
        "assertionUpdateCategoryPolicy",
        "userActivityRegister",
        "userActivityTimeout",
        "claimSystemWakeEvent",
        "adapterDetails",
        "inactivityWindow",
        "assertionUpdateActives",
        "assertionWasCoalesced",
    };
    extern void *xpc_dictionary_create(const char *const *, void *, size_t);
    extern void xpc_dictionary_set_value(void *, const char *, const void *);
    extern void xpc_dictionary_set_uint64(void *, const char *, uint64_t);
    extern void xpc_release(const void *);
    void *message = xpc_dictionary_create(NULL, NULL, 0);
    const uint8_t how = byte();

    for (int i = 0; i <= how >> 6; i++) {
        const uint8_t which = byte() % 16;
        size_t size;
        const uint8_t *bytes = piece(&size);
        const void *value = model_object(bytes, size);

        if (value == NULL)
            continue;
        xpc_dictionary_set_value(message, messages[which], value);
        xpc_release(value);
        if (which == 3)
            xpc_dictionary_set_uint64(message, "pid", (uint64_t)programs[byte() % PROGRAMS].pid);
    }
    // The dictionary may also be the one in the bytes.
    if (how & 1) {
        size_t size;
        const uint8_t *bytes = piece(&size);
        const void *value = model_object(bytes, size);
        if (value != NULL) {
            xpc_release(message);
            message = (void *)(uintptr_t)value;
        }
    }
    if (how & 2) {
        model_answer(how & 4 ? NULL : message);
    }
    else {
        if (from->connection == NULL)
            from->connection = model_connect(from->pid, from->user);
        model_send(from->connection, message);
    }
    xpc_release(message);
}

static void ends(struct program *program)
{
    if (program->connection != NULL)
        model_disconnect(program->connection);
    program->connection = NULL;
    model_process_ends(program->pid);
    // The next one to run is another process.
    program->pid += PROGRAMS;
    if (program->pid > 30000)
        program->pid -= 29400 / PROGRAMS * PROGRAMS;
}

struct change { // IOPMSystemCapabilityChangeParameters
    uint32_t reference, wait, flags, reserved, from, to, more[4];
};
static uint32_t capabilities = 15;
static void change_to(uint32_t to)
{
    enum { CHANGES = 0xe0000340, WILL = 1, DID = 2 };
    struct change change = {.reference = 7, .flags = WILL, .from = capabilities, .to = to};

    model_kernel_says(CHANGES, &change);
    change.flags = DID;
    model_kernel_says(CHANGES, &change);
    capabilities = to;
}

// The events outlive the programs that asked for them.
static void cancel_events(void *context)
{
    const caller root = {{0, 0, 0, 0, 0, 501}};
    int code;

    (void)context;
    _io_pm_schedule_power_event(1, root, 0, 0, 2, &code);
    _io_pm_cancel_repeat_events(1, root, &code);
}

int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc, (void)argv;
    model_start();
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const uint32_t states[] = {0, 1, 9, 15};

    at = data;
    end = data + size;
    given_count = 0;
    memset(given, 0, sizeof(given));
    model_entitle((byte() & 1) != 0);
    for (int steps = 0; at < end && steps < 64; steps++) {
        const uint8_t step = byte();
        struct program *program = &programs[(step >> 6) % PROGRAMS];

        switch (step & 15) {
        default:
            model_serve(mach_message, program);
            break;
        case 8:
        case 9:
        case 10:
        case 11:
            xpc_message(program);
            break;
        case 12:
            ends(program);
            break;
        case 13:
            model_advance(1U << byte() % 17);
            break;
        case 15: {
            // kIOMessageCanSystemSleep and what follows it: will, will not, has powered on.
            static const uint32_t asked[] = {0xe0000270, 0xe0000280, 0xe0000290, 0xe0000300};
            model_kernel_asks(asked[byte() % 4], 7);
            break;
        }
        case 14:
            change_to(states[byte() % 4]);
            break;
        }
    }
    change_to(15);
    model_serve(cancel_events, NULL);
    for (int i = 0; i < PROGRAMS; i++)
        ends(&programs[i]);
    while (model_answer(NULL)) {
    }
    // What powerd keeps of a process longest are its statistics, for a minute.
    model_advance(120);
    if (model_process_remains() != 0)
        model_stop("powerd still keeps something of a process that has ended");
    return 0;
}
