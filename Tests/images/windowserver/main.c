// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Process 1 (roles.h, Tests/boot/smoke-windowserver.sh).

#include <fcntl.h>
#include <mach/notify.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "programs.h"
#include "roles.h"
#include "ws_port_message.h"

enum port { SERVICE, CONTROL, PORTS };

static struct {
    mach_port_t bootstrap;
    mach_port_t notices;
    mach_port_t set;
    mach_port_t ports[PORTS]; // names of both rights, or of the one to send
    bool here[PORTS];         // the right to receive is, and no server has it
    pid_t server;             // 0: none runs
    bool wanted;
    bool kill_expected;
    int (*server_part)(void);
    bool trouble;     // a server is still to be ended
    mach_port_t over; // who waits for the end of that
    uint32_t epoch;
    uint32_t die_at;
    bool die_in_script; // at die_at, or when the script is over
    uint32_t servers;   // that were started
    uint32_t deaths;    // of them
    uint32_t *offline;  // the last programs' `programs_offline`, in memory that children share
} L;

// ---- ports ----

static void port_new(mach_port_t *port)
{
    const mach_port_t self = mach_task_self();
    if (mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, port) != KERN_SUCCESS ||
        mach_port_insert_right(self, *port, *port, MACH_MSG_TYPE_MAKE_SEND) != KERN_SUCCESS)
        abort();
    mach_port_limits_t limit = {.mpl_qlimit = 64};
    mach_port_set_attributes(self, *port, MACH_PORT_LIMITS_INFO, (mach_port_info_t)&limit,
                             MACH_PORT_LIMITS_INFO_COUNT);
}

static void check_in(mach_msg_header_t *message)
{
    const bool is_server = ((const struct check_in *)message)->is_server != 0;
    struct check_in_reply reply = {
        .header = {.msgh_bits =
                       MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0) | MACH_MSGH_BITS_COMPLEX,
                   .msgh_size = sizeof reply,
                   .msgh_remote_port = message->msgh_remote_port},
        .body = {2},
        .epoch = L.epoch,
        .die_at = L.die_at};
    mach_msg_port_descriptor_t *rights[PORTS] = {&reply.service, &reply.control};
    message->msgh_remote_port = MACH_PORT_NULL;
    for (int i = 0; i < PORTS; i++) {
        *rights[i] = (mach_msg_port_descriptor_t){
            .name = L.ports[i],
            .disposition = is_server ? MACH_MSG_TYPE_MOVE_RECEIVE : MACH_MSG_TYPE_COPY_SEND,
            .type = MACH_MSG_PORT_DESCRIPTOR};
        if (!is_server)
            continue;
        mach_port_t previous = MACH_PORT_NULL;
        CHECK(L.here[i]);
        CHECK(mach_port_request_notification(
                  mach_task_self(), L.ports[i], MACH_NOTIFY_PORT_DESTROYED, 0, L.notices,
                  MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous) == KERN_SUCCESS);
        L.here[i] = false;
    }
    L.die_at = is_server ? 0 : L.die_at;
    if (mach_msg(&reply.header, MACH_SEND_MSG, sizeof reply, 0, MACH_PORT_NULL, 0,
                 MACH_PORT_NULL) != MACH_MSG_SUCCESS)
        mach_msg_destroy(&reply.header);
}

static void server_start(void);

static void trouble_answer(void)
{
    if (L.over == MACH_PORT_NULL || L.server == 0)
        return;
    if (L.trouble) {
        if (L.die_in_script)
            kill(L.server, SIGKILL);
        return;
    }
    mach_msg_header_t answer = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0),
                                .msgh_size = sizeof answer,
                                .msgh_remote_port = L.over,
                                .msgh_id = TROUBLE_OVER_ID};
    if (mach_msg(&answer, MACH_SEND_MSG, sizeof answer, 0, MACH_PORT_NULL, 0, MACH_PORT_NULL) !=
        MACH_MSG_SUCCESS)
        mach_msg_destroy(&answer);
    L.over = MACH_PORT_NULL;
}

// Does what came, for so long or until something came.
static void pump(uint32_t milliseconds)
{
    union {
        mach_msg_header_t header;
        struct check_in check_in;
        mach_port_destroyed_notification_t destroyed;
        uint8_t bytes[512];
    } m;
    if (mach_msg(&m.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, L.set, milliseconds,
                 MACH_PORT_NULL) == MACH_MSG_SUCCESS) {
        if (m.header.msgh_id == CHECK_IN_ID) {
            check_in(&m.header);
        }
        else if (m.header.msgh_id == TROUBLE_OVER_ID) {
            L.over = m.header.msgh_remote_port;
            m.header.msgh_remote_port = MACH_PORT_NULL;
        }
        else if (m.header.msgh_id == MACH_NOTIFY_PORT_DESTROYED) {
            for (int i = 0; i < PORTS; i++) {
                if (m.destroyed.not_port.name == L.ports[i]) {
                    L.here[i] = true;
                    m.destroyed.not_port.name = MACH_PORT_NULL;
                }
            }
        }
        mach_msg_destroy(&m.header);
    }
    int status = 0;
    if (L.server != 0 && waitpid(L.server, &status, WNOHANG) == L.server) {
        L.server = 0;
        L.deaths++;
        const bool killed = WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL;
        CHECK(killed ? L.kill_expected : WIFEXITED(status) && WEXITSTATUS(status) == 0);
        if (!killed && !WIFEXITED(status))
            printf("windowserver: the server was ended by signal %d\n", WTERMSIG(status));
        if (killed && L.die_in_script)
            L.trouble = false;
    }
    if (L.wanted && L.server == 0 && L.here[SERVICE] && L.here[CONTROL])
        server_start();
    trouble_answer();
}

// ---- processes ----

static pid_t child_start(int (*part)(void))
{
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        checks = 0;
        failures = 0;
        int status = part();
        fflush(stdout);
        _exit(status);
    }
    CHECK(child > 0);
    return child;
}

// A program of its own, for what may not be used after a fork: CoreFoundation.
static pid_t program_start(const char *path)
{
    extern char **environ;
    char *const arguments[] = {(char *)path, NULL};
    pid_t child = 0;
    fflush(stdout);
    CHECK(posix_spawn(&child, path, NULL, NULL, arguments, environ) == 0);
    return child;
}

static void server_start(void)
{
    L.epoch++;
    L.servers++;
    L.server = child_start(L.server_part);
}

static uint64_t ms(void)
{
    return ws_port_now() / 1000000;
}

#define CHILD_KILLED (-SIGKILL)
#define CHILD_LATE (-1000)

// A child's status, or less than 0 for the signal that ended it.
static int child_wait(pid_t child, uint32_t milliseconds)
{
    const uint64_t end = ms() + milliseconds;
    int status = 0;
    while (waitpid(child, &status, WNOHANG) != child) {
        if (ms() > end) {
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            return CHILD_LATE;
        }
        pump(5);
    }
    return WIFSIGNALED(status) ? -WTERMSIG(status) : WEXITSTATUS(status);
}

static void pump_for(uint32_t milliseconds)
{
    const uint64_t end = ms() + milliseconds;
    while (ms() < end)
        pump(1);
}

static struct state state_quiet(void) // with nobody connected
{
    struct state state = {0};
    for (int i = 0; i < 500; i++) {
        pump(5);
        if (state_ask(L.ports[CONTROL], &state, 200) && state.connections == 0 && state.idle)
            return state;
    }
    CHECK(!"the server is quiet, with nobody connected");
    return state;
}

// Nothing is left of any program.
static void clean_check(const struct state *before)
{
    struct state now = state_quiet();
    CHECK(now.surfaces == 0 && now.mapped == 0 && now.programs == 0);
    if (now.epoch != before->epoch)
        return;
    CHECK(now.names == before->names);
    if (now.names != before->names)
        printf("windowserver: %u rights, and %u before\n", now.names, before->names);
}

static int play_main(void)
{
    const int status = programs_main();
    *L.offline = programs_offline;
    return status;
}

static pid_t play_start(void)
{
    *L.offline = 0;
    L.deaths = 0;
    return child_start(play_main);
}

static void play_wait(pid_t programs)
{
    int result = child_wait(programs, 120000);
    CHECK(result == 0);
    CHECK(*L.offline <= L.deaths);
    if (result == CHILD_LATE)
        printf("windowserver: the programs did not end\n");
}

static void play_check(void)
{
    play_wait(play_start());
}

static uint32_t dice = 12345;
static uint32_t roll(uint32_t sides)
{
    dice = dice * 1103515245u + 12345u;
    return (dice >> 16) % sides;
}

// ---- the plan ----

static void said(const char *what, uint64_t since)
{
    printf("windowserver: %s: %lu failed so far, %llu ms\n", what, failures,
           (unsigned long long)(ms() - since));
    fflush(stdout);
}

// The server ends, and gives the ports back.
static void server_end(void)
{
    L.wanted = false;
    L.kill_expected = false; // the kernel, too, kills a program that does what it must not
    CHECK(control_send(L.ports[CONTROL], (struct control){.kind = CONTROL_END}));
    for (int i = 0; i < 2000 && (L.server != 0 || !L.here[SERVICE] || !L.here[CONTROL]); i++)
        pump(5);
    CHECK(L.server == 0 && L.here[SERVICE] && L.here[CONTROL]);
}

// Tests/boot/smoke-windowserver-display.sh, which looks at the screen.
static void display_plan(bool modes)
{
    L.server_part = display_server_main;
    L.kill_expected = true;
    L.wanted = true;
    CHECK(child_wait(child_start(modes ? display_modes_main : display_single_main), 600000) == 0);
    CHECK(L.servers == 8);
    server_end();
    printf("display: %lu checks, %lu failed\n", checks, failures);
    printf("display: done\n");
    fflush(stdout);
}

int main(void)
{
    enum { DEATHS = 48, KILLS = 16, LEAK_ROUNDS = 20 };
    const mach_port_t self = mach_task_self();
    uint64_t start;

    if (open("/dev/console", O_RDWR | O_NOCTTY) != 0 || dup(0) != 1 || dup(0) != 2)
        return 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("windowserver: begin\n");
    port_new(&L.bootstrap);
    port_new(&L.notices);
    port_new(&L.ports[SERVICE]);
    port_new(&L.ports[CONTROL]);
    L.here[SERVICE] = L.here[CONTROL] = true;
    if (mach_port_allocate(self, MACH_PORT_RIGHT_PORT_SET, &L.set) != KERN_SUCCESS ||
        mach_port_insert_member(self, L.bootstrap, L.set) != KERN_SUCCESS ||
        mach_port_insert_member(self, L.notices, L.set) != KERN_SUCCESS)
        abort();
    CHECK(task_set_bootstrap_port(self, L.bootstrap) == KERN_SUCCESS); // what children get

    static char arguments[1024];
    size_t size = sizeof arguments - 1;
    CHECK(sysctlbyname("kern.bootargs", arguments, &size, NULL, 0) == 0);
    const char *plan = strstr(arguments, "display=");
    if (plan != NULL) {
        display_plan(strncmp(plan, "display=modes", 13) == 0);
        for (;;)
            pause();
    }
    L.server_part = server_main;
    L.offline = mmap(NULL, vm_page_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    if (L.offline == MAP_FAILED)
        abort();

    start = ms();
    CHECK(child_wait(child_start(facts_main), 60000) == 0);
    CHECK(child_wait(child_start(victim_main), 60000) == CHILD_KILLED);
    said("the kernel is as the transport takes it to be", start);

    // The programs come first, and wait for a server.
    start = ms();
    pid_t early = play_start();
    pump_for(100);
    L.wanted = true;
    play_wait(early);
    struct state before = state_quiet();
    play_check();
    clean_check(&before);
    struct state after = state_quiet();
    const uint32_t turns = after.turns - before.turns;
    CHECK(turns > 100);
    printf("windowserver: the script took the server %u turns\n", turns);
    said("the script in two processes", start);

    start = ms();
    CHECK(child_wait(child_start(hostile_main), 120000) == 0);
    clean_check(&before);
    said("a hostile program", start);

    start = ms();
    CHECK(child_wait(child_start(latency_main), 120000) == 0);
    clean_check(&before);
    said("times", start);

    start = ms();
    L.kill_expected = true;
    const uint32_t before_loop = L.servers;
    const pid_t loop = program_start("/bin/run-loop");
    CHECK(loop > 0 && child_wait(loop, 120000) == 0);
    CHECK(L.servers == before_loop + 1);
    clean_check(&before);
    L.kill_expected = false;
    before = state_quiet();
    said("a program with a run loop", start);

    // Each time a server that dies at another turn of the script, and one that lives.
    start = ms();
    for (uint32_t i = 0; i < DEATHS; i++) {
        L.kill_expected = true;
        L.wanted = false;
        if (L.server != 0)
            kill(L.server, SIGKILL);
        while (L.server != 0 || !L.here[SERVICE] || !L.here[CONTROL])
            pump(5);
        L.die_at = 1 + i * turns / DEATHS;
        L.epoch = 0; // nobody is left from before; there are 127
        L.trouble = L.die_in_script = true;
        const uint32_t servers = L.servers;
        const unsigned long failed = failures;
        L.wanted = true;
        play_check();
        CHECK(L.servers == servers + 2 && !L.trouble);
        L.die_in_script = false;
        if (failures != failed)
            printf("windowserver: with a server that died at turn %u\n", 1 + i * turns / DEATHS);
    }
    said("the server dies in the script", start);

    // At any moment, also within a frame or a message, and more than once.
    start = ms();
    for (int i = 0; i < KILLS; i++) {
        L.trouble = true;
        pid_t programs = play_start();
        uint32_t servers = 0;
        for (int k = 0; k < 3; k++) {
            pump_for(5 + roll(200));
            servers = L.servers;
            if (L.server != 0)
                kill(L.server, SIGKILL);
        }
        while (L.servers == servers)
            pump(1);
        L.trouble = false;
        play_wait(programs);
    }
    said("the server is killed under load", start);

    L.kill_expected = false;
    before = state_quiet();
    start = ms();
    for (int i = 0; i < KILLS; i++) {
        pid_t programs = child_start(programs_main);
        pump_for(5 + roll(300));
        kill(programs, SIGKILL);
        int result = child_wait(programs, 60000);
        CHECK(result == CHILD_KILLED || result == 0);
        clean_check(&before);
    }
    play_check();
    clean_check(&before);
    said("programs are killed", start);

    // What one round leaves behind, many leave more of.
    start = ms();
    for (int i = 0; i < 3; i++)
        play_check();
    before = state_quiet();
    for (int i = 0; i < LEAK_ROUNDS; i++)
        play_check();
    after = state_quiet();
    clean_check(&before);
    printf("windowserver: the server has %llu KiB, and had %llu before %d scripts\n",
           (unsigned long long)after.footprint / 1024, (unsigned long long)before.footprint / 1024,
           LEAK_ROUNDS);
    CHECK(after.footprint < before.footprint + 128 * 1024);
    said("nothing is left behind", start);

    server_end();
    printf("windowserver: %lu checks, %lu failed\n", checks, failures);
    printf("windowserver: done\n");
    fflush(stdout);
    for (;;)
        pause();
}
