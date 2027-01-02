// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Known messages to powerd and what has to come of them: those that do something, those that powerd
// refuses, and those that come when there is little to answer.

#include <CoreFoundation/CoreFoundation.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "model.h"
#include "powerd.h"

void *xpc_dictionary_create(const char *const *, void *, size_t);
void xpc_dictionary_set_value(void *, const char *, const void *);
void xpc_dictionary_set_uint64(void *, const char *, uint64_t);
void xpc_release(const void *);
int vm_deallocate(uint32_t, uintptr_t, size_t);

enum {
    SUCCESS = 0,
    BAD_ARGUMENT = (int)0xe00002c2,
    NOT_PERMITTED = (int)0xe00002e2,
    NOT_PRIVILEGED = (int)0xe00002c1,
    NOT_FOUND = (int)0xe00002f0,
};

static int checks, failures;
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            fprintf(stderr, "check.c:%d: %s\n", __LINE__, #condition);                             \
        }                                                                                          \
    } while (0)
#define CHECK_IS(value, wanted)                                                                    \
    do {                                                                                           \
        const long is = (value), should = (wanted);                                                \
        checks++;                                                                                  \
        if (is != should) {                                                                        \
            failures++;                                                                            \
            fprintf(stderr, "check.c:%d: %s is %#lx, not %#lx\n", __LINE__, #value, is, should);   \
        }                                                                                          \
    } while (0)

// A dictionary in the form that system.c reads.
static uint8_t list[1024];
static size_t list_size;
static void put(const void *from, size_t size)
{
    memcpy(list + list_size, from, size);
    list_size += size;
}
static void put_byte(size_t value)
{
    put(&(uint8_t){(uint8_t)value}, 1);
}
static void begin(void)
{
    list_size = 0;
    put_byte(11);
    put_byte(0);
}
static void key(const char *name)
{
    list[1]++;
    put_byte(model_name(name));
}
static void string(const char *name, const char *value)
{
    key(name);
    put_byte(7);
    put_byte(strlen(value));
    put(value, strlen(value));
}
static void number(const char *name, int64_t value)
{
    key(name);
    put_byte(2);
    put(&value, sizeof(value));
}
static void real(const char *name, double value)
{
    key(name);
    put_byte(4);
    put(&value, sizeof(value));
}
static void truth(const char *name, bool value)
{
    key(name);
    put_byte(value);
}
static void date(const char *name, uint32_t from_now)
{
    const uint64_t value = from_now;
    key(name);
    put_byte(9);
    put(&value, sizeof(value));
}

// Who sends, and how the list goes with the message.
static caller who(int pid, uint32_t user)
{
    return (caller){{user, user, user, user, user, (uint32_t)pid}};
}
static int status;
static uintptr_t sent(void)
{
    return model_memory(list, list_size);
}
enum { ROOT = 501, USER = 502, OTHER_USER = 503, NAMELESS = 504 };
static uint32_t user_of(int pid)
{
    return pid == ROOT ? 0 : 1000 + (uint32_t)pid % 500;
}

static struct {
    int pid, number, other;
    int id;
} call;

// Runs one of the functions below where powerd takes its messages, and gives back its status.
static int serve(void (*function)(void *), int pid)
{
    call.pid = pid;
    status = -1;
    model_serve(function, NULL);
    CHECK_IS((long)model_memory_live(), 0);
    return status;
}
#define WHO who(call.pid, user_of(call.pid))

static void create(void *context)
{
    int x, y;
    (void)context;
    _io_pm_assertion_create(1, WHO, sent(), (uint32_t)list_size, &call.id, &x, &y, &status);
}
static void set(void *context)
{
    int x, y, z;
    (void)context;
    _io_pm_assertion_set_properties(1, WHO, call.id, sent(), (uint32_t)list_size, &x, &y, &z,
                                    &status);
}
static void release(void *context)
{
    int x, y, z;
    (void)context;
    _io_pm_assertion_retain_release(1, WHO, call.id, -1, &x, &y, &z, &status);
}
static void new_source(void *context)
{
    (void)context;
    _io_ps_new_pspowersource(1, WHO, &call.id, &status);
}
static void update_source(void *context)
{
    (void)context;
    _io_ps_update_pspowersource(1, WHO, call.id, sent(), (uint32_t)list_size, &status);
}
static void schedule(void *context)
{
    (void)context;
    _io_pm_schedule_power_event(1, WHO, sent(), (uint32_t)list_size, call.number, &status);
}
static void repeat(void *context)
{
    (void)context;
    _io_pm_schedule_repeat_event(1, WHO, sent(), (uint32_t)list_size, 0, &status);
}
static void history(void *context)
{
    uintptr_t out = 0;
    uint32_t size = 0;
    (void)context;
    _io_pm_hid_event_copy_history(1, &out, &size, &status);
    vm_deallocate(0, out, size);
}
static void activity(void *context)
{
    uintptr_t out = 0;
    uint32_t size = 0, entries = (uint32_t)call.number, overflow;
    (void)context;
    _io_pm_assertion_activity_log(1, WHO, &out, &size, &entries, &overflow, &status);
    vm_deallocate(0, out, size);
    call.number = (int)entries;
}
static void connect_to_sleep(void *context)
{
    char name[NAME_SIZE] = "";
    uint32_t connection;
    (void)context;
    // No name, and no wish to hear of anything yet.
    _io_pm_connection_create(1, WHO, name, 0xffff, &connection, &status);
    call.id = (int)connection;
    if (call.number)
        _io_pm_connection_schedule_notification(1, WHO, connection, 0x5003, 0, &status);
}

static void release_connection(void *context)
{
    (void)context;
    _io_pm_connection_release(1, (uint32_t)call.id, &status, WHO);
}

static void *connection_of(int pid)
{
    return model_connect(pid, user_of(pid));
}
// An XPC message whose one value is the list.
static void send(void *connection, const char *message)
{
    void *dictionary = xpc_dictionary_create(NULL, NULL, 0);
    const void *value = model_object(list, list_size);

    xpc_dictionary_set_value(dictionary, message, value);
    model_send(connection, dictionary);
    xpc_release(value);
    xpc_release(dictionary);
}

static void assertion(const char *type)
{
    begin();
    string("AssertType", type);
    string("AssertName", "check");
    number("AssertLevel", 255);
}

static void assertions(void)
{
    assertion("PreventUserIdleSystemSleep");
    CHECK_IS(serve(create, USER), SUCCESS);
    CHECK(call.id != 0);
    begin();
    number("AssertLevel", 0);
    CHECK_IS(serve(set, USER), SUCCESS);
    // Another program's assertion is none of its business.
    CHECK(serve(set, OTHER_USER) != SUCCESS);
    CHECK_IS(serve(release, USER), SUCCESS);
    CHECK(serve(release, USER) != SUCCESS);

    assertion("no such type");
    CHECK(serve(create, USER) != SUCCESS);
    // Every value of the wrong type.
    begin();
    number("AssertType", 1);
    CHECK_IS(serve(create, USER), BAD_ARGUMENT);
    begin();
    string("AssertType", "PreventUserIdleSystemSleep");
    string("AssertLevel", "high");
    CHECK_IS(serve(create, USER), BAD_ARGUMENT);

    // Times that are no time.
    static const double times[] = {-1, 1e300, (double)NAN, (double)INFINITY, 0.5};
    for (size_t i = 0; i < sizeof(times) / sizeof(*times); i++) {
        assertion("PreventUserIdleSystemSleep");
        real("TimeoutSeconds", times[i]);
        CHECK_IS(serve(create, OTHER_USER), SUCCESS);
        model_advance(2);
        begin();
        real("TimeoutSeconds", times[i]);
        serve(set, OTHER_USER);
    }
}

static void power_source(const char *type, const char *transport)
{
    begin();
    string("Name", "check");
    string("Type", type);
    string("Transport Type", transport);
    string("Power Source State", "Battery Power");
    number("Current Capacity", 50);
    number("Max Capacity", 100);
    truth("Is Present", true);
}

static void power_sources(void)
{
    CHECK_IS(serve(new_source, USER), SUCCESS);
    power_source("Accessory Source", "USB");
    CHECK_IS(serve(update_source, USER), SUCCESS);
    CHECK(serve(update_source, OTHER_USER) != SUCCESS);
    power_source("UPS", "USB");
    CHECK_IS(serve(update_source, USER), NOT_PRIVILEGED);
    power_source("InternalBattery", "Internal");
    CHECK_IS(serve(update_source, USER), NOT_PRIVILEGED);
    power_source("Accessory Source", "Internal");
    CHECK_IS(serve(update_source, USER), NOT_PRIVILEGED);
    begin();
    string("Name", "without a type");
    CHECK_IS(serve(update_source, USER), NOT_PRIVILEGED);
    begin();
    number("Type", 1);
    CHECK_IS(serve(update_source, USER), BAD_ARGUMENT);

    CHECK_IS(serve(new_source, ROOT), SUCCESS);
    power_source("UPS", "USB");
    CHECK_IS(serve(update_source, ROOT), SUCCESS);
}

static int repeating(int64_t minute, int64_t days)
{
    begin();
    key("RepeatingPowerOn");
    put_byte(11);
    put_byte(3);
    put_byte(model_name("eventtype"));
    put_byte(7);
    put_byte(strlen("wakepoweron"));
    put("wakepoweron", strlen("wakepoweron"));
    put_byte(model_name("time"));
    put_byte(2);
    put(&minute, sizeof(minute));
    put_byte(model_name("weekdays"));
    put_byte(2);
    put(&days, sizeof(days));
    return serve(repeat, ROOT);
}

static void events(void)
{
    call.number = 1; // kIOPMSchedulePowerEvent's "add"
    begin();
    string("eventtype", "wake");
    string("scheduledby", "check");
    date("time", 3600);
    CHECK(serve(schedule, USER) != SUCCESS);
    CHECK_IS(serve(schedule, ROOT), SUCCESS);
    begin();
    string("eventtype", "wake");
    string("time", "soon");
    CHECK_IS(serve(schedule, ROOT), BAD_ARGUMENT);

    // A minute of the day on days of the week.
    CHECK_IS(repeating(8 * 60, 0x7f), SUCCESS);
    CHECK_IS(repeating(24 * 60, 0x7f), BAD_ARGUMENT);
    CHECK_IS(repeating(-1, 0x7f), BAD_ARGUMENT);
    CHECK_IS(repeating(8 * 60, 0x80), BAD_ARGUMENT);
}

// A connection goes when the process that made it says so, and no other.
static void connections(void)
{
    for (int notified = 0; notified < 2; notified++) {
        call.number = notified;
        CHECK_IS(serve(connect_to_sleep, USER), SUCCESS);
        CHECK_IS(serve(release_connection, OTHER_USER), NOT_PERMITTED);
        CHECK_IS(serve(release_connection, ROOT), NOT_PERMITTED);
        CHECK_IS(serve(release_connection, USER), SUCCESS);
        CHECK_IS(serve(release_connection, USER), NOT_FOUND);
    }
}

// Requests when there is nothing to report, without a list, and from a program without a name.
static void unusual(void)
{
    void *first = connection_of(USER);
    void *second = connection_of(NAMELESS);

    CHECK_IS(serve(history, USER), NOT_FOUND);
    model_entitle(true);
    call.number = 0;
    serve(activity, USER);
    serve(activity, USER);
    begin();
    send(first, "claimSystemWakeEvent");
    model_entitle(false);
    send(first, "assertionCopyActivityUpdate");
    assertion("no such type");
    send(first, "assertionCreate");
    assertion("PreventUserIdleSystemSleep");
    number("AsyncClientAssertionId", 7);
    send(first, "assertionCreate");
    send(first, "assertionUpdateCategoryPolicy");
    send(first, "adapterDetails");
    send(first, "assertionInitialConnection");
    send(first, "assertionInitialConnection");
    begin();
    number("ActivityTimeout", 30);
    send(first, "userActivityRegister");
    send(first, "userActivityRegister");
    send(second, "assertionActivityLog");
    send(second, "assertionInitialConnection");

    call.number = 0;
    CHECK_IS(serve(connect_to_sleep, OTHER_USER), SUCCESS);
    call.number = 1;
    CHECK_IS(serve(connect_to_sleep, OTHER_USER), SUCCESS);
    struct { // IOPMSystemCapabilityChangeParameters
        uint32_t reference, wait, flags, reserved, from, to, more[4];
    } change = {7, 0, 1, 0, 15, 0, {0}};
    model_kernel_says(0xe0000340, &change);
    model_advance(60);
    change.flags = 2;
    model_kernel_says(0xe0000340, &change);

    model_disconnect(first);
    model_disconnect(second);
}

int main(void)
{
    model_start();
    assertions();
    power_sources();
    events();
    connections();
    unusual();

    for (int pid = ROOT; pid <= NAMELESS; pid++)
        model_process_ends(pid);
    while (model_answer(NULL)) {
    }
    model_advance(120);
    CHECK_IS((long)model_process_remains(), 0);
    printf("powerd: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
