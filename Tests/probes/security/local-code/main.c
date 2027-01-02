// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What macOS lets a program do that no one but its author signed: its flags, the
// memory it may make executable, which entitlement keys stop it or reach it, which
// libraries it may load, and what a set-user-ID copy and a script get.
// Spec: Docs/design/CODESIGN-ENFORCEMENT.md (R263 to R269).
//
// The probe copies its own file, signs the copies with codesign(1) in several ways
// and starts each with a question. It needs no password and changes no setting.
// Everything it makes is in its work directory and is removed at the end, also
// after a signal; a tool or copy that is running then is ended first. A copy that
// macOS ends may leave a crash report on the Mac. No copy asks for a sandbox,
// which would leave a container directory in the user's Library.

#include <dlfcn.h>
#include <fcntl.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach-o/ldsyms.h>
#include <mach/mach.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "../../probe.h"
#include "sign.h"

#define CS_OPS_STATUS 0
#define CS_OPS_ENTITLEMENTS_BLOB 7

int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
extern char **environ;

#if defined(__x86_64__)
#define ARCH "x86_64"
#else
#define ARCH "arm64"
#endif

// The names of what the probe made, so that leaving removes each.
#define MOST_MADE 192
static char made[MOST_MADE][64];
static int made_count;

static const char *remember(const char *name)
{
    must(made_count < MOST_MADE && strlen(name) < sizeof(made[0]), "room for a name");
    strcpy(made[made_count], name);
    return made[made_count++];
}

static void remove_made(void)
{
    for (int i = 0; i < made_count; i++)
        (void)unlink(made[i]);
}

// The tool or copy that is running, so that leaving ends it first: one that went
// on would write its file after the names were removed.
static volatile pid_t running;

static void leave(int number)
{
    pid_t child = running;

    if (child > 0) {
        (void)kill(child, SIGKILL);
        (void)waitpid(child, NULL, 0);
    }
    remove_made();
    _exit(100 + number);
}

// ---- What a copy is asked ----

static int answer_flags(const char *check)
{
    uint32_t flags = 0;
    int ret = csops(getpid(), CS_OPS_STATUS, &flags, sizeof(flags));

    if (ret != 0)
        probe_ret(check, ret, errno);
    else
        probe_note(check, "flags=0x%08x", flags);
    return 0;
}

static int answer_map(const char *check, int extra)
{
    void *page = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANON | extra, -1, 0);

    probe_ret(check, page == MAP_FAILED ? -1 : 0, errno);
    return 0;
}

static int answer_protect(const char *check)
{
    void *page = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);

    must(page != MAP_FAILED, "mmap");
    CHECK(check, mprotect(page, 0x4000, PROT_READ | PROT_EXEC));
    return 0;
}

// Two functions on pages of their own, so that making the first one's page
// writable takes the right to execute from nothing else that runs meanwhile.
__attribute__((noinline, used, section("__TEXT,__probe"), aligned(16384))) static int in_text(void)
{
    return 7;
}

__attribute__((noinline, used, section("__TEXT,__probe"), aligned(16384))) static int
after_text(void)
{
    return 8;
}

// Writes a function that only returns into memory of its own, makes the memory
// executable and calls it. The line printed last says how far it came.
static int answer_run_made(const char *check)
{
#if defined(__x86_64__)
    static const unsigned char code[] = {0xc3};
#else
    static const unsigned char code[] = {0xc0, 0x03, 0x5f, 0xd6};
#endif
    void *page = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    void (*function)(void);
    char name[96];

    must(page != MAP_FAILED, "mmap");
    memcpy(page, code, sizeof(code));
    snprintf(name, sizeof(name), "%s.executable", check);
    CHECK(name, mprotect(page, 0x4000, PROT_READ | PROT_EXEC));
    fflush(stdout);
    sys_icache_invalidate(page, sizeof(code));
    memcpy(&function, &page, sizeof(function));
    function();
    snprintf(name, sizeof(name), "%s.ran", check);
    probe_note(name, "done");
    return 0;
}

// Calls a function whose page was changed in the file after it was signed.
static int answer_changed(const char *check)
{
    char name[96];

    probe_note(check, "started");
    fflush(stdout);
    snprintf(name, sizeof(name), "%s.ran", check);
    probe_note(name, "value=%d", after_text());
    snprintf(name, sizeof(name), "%s.flags-after", check);
    return answer_flags(name);
}

// Makes a page of its own code writable, writes the byte that is there already,
// makes it executable again and runs it. Each step is a line, so the last line
// printed says how far it came.
static int answer_write_text(const char *check)
{
    size_t size = (size_t)getpagesize();
    char *page = (char *)((uintptr_t)in_text & ~(uintptr_t)(size - 1));
    volatile char *byte = (volatile char *)(uintptr_t)in_text;
    char name[96];

    snprintf(name, sizeof(name), "%s.writable", check);
    errno = 0;
    if (mprotect(page, size, PROT_READ | PROT_WRITE) != 0) {
        probe_ret(name, -1, errno);
        return 0;
    }
    probe_ret(name, 0, 0);
    *byte = *byte;
    snprintf(name, sizeof(name), "%s.written", check);
    probe_note(name, "done");
    snprintf(name, sizeof(name), "%s.executable", check);
    CHECK(name, mprotect(page, size, PROT_READ | PROT_EXEC));
    snprintf(name, sizeof(name), "%s.ran", check);
    probe_note(name, "value=%d", in_text());
    return 0;
}

// The entitlements the process has, as the kernel hands them out: the length of
// the blob and whether the key named is in it.
static int answer_entitlements(const char *check, const char *key)
{
    static char blob[16384];
    int ret;

    memset(blob, 0, sizeof(blob));
    errno = 0;
    ret = csops(getpid(), CS_OPS_ENTITLEMENTS_BLOB, blob, sizeof(blob));
    if (ret != 0) {
        probe_ret(check, ret, errno);
        return 0;
    }
    uint32_t length = ((uint32_t)(unsigned char)blob[4] << 24) |
                      ((uint32_t)(unsigned char)blob[5] << 16) |
                      ((uint32_t)(unsigned char)blob[6] << 8) | (uint32_t)(unsigned char)blob[7];
    int found = 0;

    if (length > 8 && length <= sizeof(blob)) {
        blob[length < sizeof(blob) ? length : sizeof(blob) - 1] = '\0';
        found = strstr(blob + 8, key) != NULL;
    }
    probe_note(check, "length=%u key=%d", length, found);
    return 0;
}

static int answer_open(const char *check, const char *library)
{
    void *handle = dlopen(library, RTLD_NOW);
    char name[96];

    probe_note(check, "opened=%d", handle != NULL);
    snprintf(name, sizeof(name), "%s.flags-after", check);
    return answer_flags(name);
}

// Whether a library named in DYLD_INSERT_LIBRARIES came in, and what the
// process is told of its own identity.
static int answer_inserted(const char *check)
{
    probe_note(check, "inserted=%d issetugid=%d uid=%d euid=%d",
               dlsym(RTLD_DEFAULT, "probe_library_mark") != NULL, issetugid(), (int)getuid(),
               (int)geteuid());
    return 0;
}

// ---- Exception ports ----

#ifndef EXCEPTION_IDENTITY_PROTECTED
#define EXCEPTION_IDENTITY_PROTECTED 4
#endif

static int fault(void)
{
    volatile char *nothing = NULL;

    return *nothing;
}

static void *fault_thread(void *unused)
{
    (void)unused;
    (void)fault();
    return NULL;
}

// Sets the port for bad accesses on this task: first the plain behaviour, then
// the one that hides the task's identity. The note says which the kernel took.
static kern_return_t set_port(const char *check, mach_port_t port)
{
    char name[96];
    kern_return_t plain = task_set_exception_ports(
        mach_task_self(), EXC_MASK_BAD_ACCESS, port,
        (exception_behavior_t)(EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES), THREAD_STATE_NONE);
    kern_return_t hidden = plain;

    if (plain != KERN_SUCCESS)
        hidden = task_set_exception_ports(
            mach_task_self(), EXC_MASK_BAD_ACCESS, port,
            (exception_behavior_t)(EXCEPTION_IDENTITY_PROTECTED | MACH_EXCEPTION_CODES),
            THREAD_STATE_NONE);
    snprintf(name, sizeof(name), "%s.set", check);
    if (plain == KERN_SUCCESS)
        probe_note(name, "plain=0 identity-protected=not-tried");
    else
        probe_note(name, "plain=%d identity-protected=%d", plain, hidden);
    return hidden;
}

static mach_port_t new_port(void)
{
    mach_port_t port = MACH_PORT_NULL;

    must(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS &&
             mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) ==
                 KERN_SUCCESS,
         "a port");
    return port;
}

// Waits two seconds for an exception message and returns its number, 0 for
// none. Other messages on the port are passed over: it is also the bootstrap
// port of the children. The message is never answered: the one that faulted is
// ended by whoever asked.
static int arrives(mach_port_t port)
{
    struct {
        mach_msg_header_t header;
        char rest[4096];
    } message;

    for (int tries = 0; tries < 8; tries++) {
        if (mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(message), port,
                     2000, MACH_PORT_NULL) != KERN_SUCCESS)
            return 0;
        // mach_exc and exc: the raise calls and their forms with state.
        if (message.header.msgh_id >= 2401 && message.header.msgh_id <= 2407)
            return message.header.msgh_id;
    }
    return 0;
}

static void note_child(const char *check, mach_port_t port, pid_t pid)
{
    int message = arrives(port);
    int status = 0;
    pid_t ended = waitpid(pid, &status, WNOHANG);

    // Whether it still waits tells a message that went elsewhere from none.
    if (ended != pid) {
        (void)kill(pid, SIGKILL);
        must(waitpid(pid, &status, 0) == pid, "waitpid");
    }
    probe_note(check, "delivered=%d message=%d still-there=%d child-signal=%d", message != 0,
               message, ended != pid, signal_of(status));
}

// Sets the port and becomes another program, which then faults; and starts that
// program with the port given to posix_spawn.
static int answer_exceptions_of(const char *check, const char *program)
{
    char name[96];
    char *argv[] = {(char *)program, "--answer", "fault", (char *)check, NULL};
    mach_port_t port = new_port();
    mach_port_t given = MACH_PORT_NULL;
    posix_spawnattr_t attributes;
    pid_t pid;
    int error;

    if (task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, port) == KERN_SUCCESS) {
        snprintf(name, sizeof(name), "%s.before-exec", check);
        fflush(stdout);
        pid = fork();
        must(pid >= 0, "fork");
        if (pid == 0) {
            if (task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &given) !=
                    KERN_SUCCESS ||
                set_port(name, given) != KERN_SUCCESS)
                _exit(3);
            fflush(stdout);
            execv(program, argv);
            _exit(4);
        }
        note_child(name, port, pid);
    }

    snprintf(name, sizeof(name), "%s.at-spawn", check);
    must(posix_spawnattr_init(&attributes) == 0, "posix_spawnattr_init");
    error = posix_spawnattr_setexceptionports_np(
        &attributes, EXC_MASK_BAD_ACCESS, port,
        (exception_behavior_t)(EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES), THREAD_STATE_NONE);
    if (error == 0)
        error = posix_spawn(&pid, program, NULL, &attributes, argv, environ);
    posix_spawnattr_destroy(&attributes);
    if (error != 0)
        probe_note(name, "started=0 errno=%s(%d)", probe_errno_name(error), error);
    else
        note_child(name, port, pid);
    return 0;
}

// The four ways a program comes to an exception port, each for a bad access:
// set on itself; set by the one that faults with the receive right in another
// process; set before fork and used by the child; set before exec.
static int answer_exceptions(const char *check, const char *self)
{
    char name[96];
    mach_port_t port = new_port();
    mach_port_t given = MACH_PORT_NULL;
    pthread_t thread;
    pid_t pid;

    // The parent's port reaches a child as its bootstrap port, which fork hands on.
    kern_return_t handed = task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, port);

    snprintf(name, sizeof(name), "%s.hand-on", check);
    probe_note(name, "kr=%d", handed);
    if (handed == KERN_SUCCESS) {
        snprintf(name, sizeof(name), "%s.other-holds", check);
        pid = fork();
        must(pid >= 0, "fork");
        if (pid == 0) {
            if (task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &given) !=
                    KERN_SUCCESS ||
                set_port(name, given) != KERN_SUCCESS)
                _exit(3);
            _exit(fault());
        }
        note_child(name, port, pid);

        snprintf(name, sizeof(name), "%s.before-exec", check);
        pid = fork();
        must(pid >= 0, "fork");
        if (pid == 0) {
            char *argv[] = {(char *)self, "--answer", "fault", name, NULL};

            if (task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &given) !=
                    KERN_SUCCESS ||
                set_port(name, given) != KERN_SUCCESS)
                _exit(3);
            execv(self, argv);
            _exit(4);
        }
        note_child(name, port, pid);
    }

    snprintf(name, sizeof(name), "%s.before-fork", check);
    if (set_port(name, port) == KERN_SUCCESS) {
        pid = fork();
        must(pid >= 0, "fork");
        if (pid == 0)
            _exit(fault());
        note_child(name, port, pid);
    }

    // Last, since a message that arrives leaves the thread that faulted waiting.
    snprintf(name, sizeof(name), "%s.on-itself", check);
    if (set_port(name, port) == KERN_SUCCESS) {
        int message;

        must(pthread_create(&thread, NULL, fault_thread, NULL) == 0, "a thread");
        message = arrives(port);
        probe_note(name, "delivered=%d message=%d", message != 0, message);
    }
    return 0;
}

static int answer(int argc, char **argv)
{
    const char *what = argv[2];
    const char *check = argv[3];
    const char *more = argc > 4 ? argv[4] : "";

    quiet_signals();
    alarm(20);
    if (strcmp(what, "flags") == 0)
        return answer_flags(check);
    if (strcmp(what, "mmap-rwx") == 0)
        return answer_map(check, 0);
    if (strcmp(what, "mmap-jit") == 0)
        return answer_map(check, MAP_JIT);
    if (strcmp(what, "mprotect-x") == 0)
        return answer_protect(check);
    if (strcmp(what, "write-text") == 0)
        return answer_write_text(check);
    if (strcmp(what, "entitlements") == 0)
        return answer_entitlements(check, more);
    if (strcmp(what, "dlopen") == 0)
        return answer_open(check, more);
    if (strcmp(what, "inserted") == 0)
        return answer_inserted(check);
    if (strcmp(what, "exceptions") == 0)
        return answer_exceptions(check, argv[0]);
    if (strcmp(what, "exceptions-of") == 0)
        return answer_exceptions_of(check, more);
    if (strcmp(what, "run-made") == 0)
        return answer_run_made(check);
    if (strcmp(what, "changed") == 0)
        return answer_changed(check);
    if (strcmp(what, "fault") == 0)
        return fault();
    return 2;
}

// ---- What the probe does with its copies ----

// Runs a program and waits for it. Returns the wait status, or -1 with errno
// set when it did not start.
static int run(char *const argv[], char *const envp[], int quiet)
{
    posix_spawn_file_actions_t actions;
    pid_t pid = 0;
    int status = 0;
    int error;

    fflush(stdout);
    posix_spawn_file_actions_init(&actions);
    if (quiet) {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }
    error = posix_spawn(&pid, argv[0], &actions, NULL, argv, envp);
    posix_spawn_file_actions_destroy(&actions);
    if (error != 0) {
        errno = error;
        return -1;
    }
    running = pid;
    must(waitpid(pid, &status, 0) == pid, "waitpid");
    running = 0;
    return status;
}

// Asks a copy one question. The copy prints its own line; this adds how it ended.
static void ask_with(const char *program, const char *what, const char *check, const char *more,
                     const char *insert)
{
    char path[160], variable[200], end[96];
    char *argv[] = {path, "--answer", (char *)what, (char *)check, (char *)more, NULL};
    char *envp[] = {"PATH=/usr/bin:/bin", NULL, NULL};
    int status;

    snprintf(path, sizeof(path), "./%s", program);
    if (more[0] == '\0')
        argv[4] = NULL;
    if (insert != NULL) {
        snprintf(variable, sizeof(variable), "DYLD_INSERT_LIBRARIES=%s", insert);
        envp[1] = variable;
    }
    snprintf(end, sizeof(end), "%s.end", check);
    errno = 0;
    status = run(argv, envp, 0);
    if (status == -1)
        probe_note(end, "started=0 errno=%s(%d)", probe_errno_name(errno), errno);
    else
        probe_note(end, "started=1 status=0x%x signal=%d", status, signal_of(status));
}

static void ask(const char *program, const char *what, const char *check, const char *more)
{
    ask_with(program, what, check, more, NULL);
}

static void copy_file(const char *from, const char *to, mode_t mode)
{
    static char bytes[65536];
    char beside[64];
    int in = open(from, O_RDONLY);
    int out = open(remember(to), O_WRONLY | O_CREAT | O_EXCL, 0700);
    ssize_t length;

    // codesign(1) writes its result beside the file under this name first.
    snprintf(beside, sizeof(beside), "%s.cstemp", to);
    (void)remember(beside);

    must(in >= 0 && out >= 0, "open for a copy");
    while ((length = read(in, bytes, sizeof(bytes))) > 0)
        must(write(out, bytes, (size_t)length) == length, "write a copy");
    must(length == 0, "read for a copy");
    close(in);
    close(out);
    must(chmod(to, mode) == 0, "chmod a copy");
}

static void write_text(const char *name, const char *text)
{
    FILE *file = fopen(remember(name), "wx");

    must(file != NULL && fputs(text, file) >= 0 && fclose(file) == 0, "write a file");
}

// codesign(1) with the arguments given after the file's name. Notes the exit
// status: a copy that could not be signed answers nothing useful.
static void codesign(const char *check, const char *file, const char *a, const char *b,
                     const char *c, const char *d)
{
    char *argv[] = {"/usr/bin/codesign", (char *)a, (char *)b, (char *)c, (char *)d, NULL, NULL};
    char name[96];
    int count = 1;

    while (count < 5 && argv[count] != NULL)
        count++;
    argv[count] = (char *)file;
    snprintf(name, sizeof(name), "%s.codesign", check);
    probe_note(name, "status=0x%x", run(argv, environ, 1));
}

// A copy signed ad hoc with one entitlement key and its value, in the words of a
// property list.
static void entitled_copy(const char *self, const char *program, const char *key, const char *value)
{
    char plist[64], text[512], name[96];
    char *argv[] = {"/usr/bin/codesign", "-f", "-s", "-", "--entitlements", plist,
                    (char *)program,     NULL};

    snprintf(plist, sizeof(plist), "%s.plist", program);
    snprintf(text, sizeof(text),
             "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             "<plist version=\"1.0\"><dict><key>%s</key>%s</dict></plist>\n",
             key, value);
    write_text(plist, text);
    copy_file(self, program, 0700);
    snprintf(name, sizeof(name), "%s.codesign", program);
    probe_note(name, "status=0x%x", run(argv, environ, 1));
}

// R263: flags and memory.
static void memory(const char *self)
{
    static const char *const questions[] = {"flags", "mmap-rwx", "mmap-jit", "mprotect-x",
                                            "write-text"};
    static const char *const programs[] = {"linker", "adhoc", "runtime", "unsigned"};
    char check[96];

    copy_file(self, "linker", 0700);
    copy_file(self, "adhoc", 0700);
    codesign("adhoc", "adhoc", "-f", "-s", "-", NULL);
    copy_file(self, "runtime", 0700);
    {
        char *argv[] = {"/usr/bin/codesign", "-f", "-s", "-", "-o", "runtime", "runtime", NULL};

        probe_note("runtime.codesign", "status=0x%x", run(argv, environ, 1));
    }
    copy_file(self, "unsigned", 0700);
    codesign("unsigned", "unsigned", "--remove-signature", NULL, NULL, NULL);

    for (size_t p = 0; p < sizeof(programs) / sizeof(programs[0]); p++) {
        for (size_t q = 0; q < sizeof(questions) / sizeof(questions[0]); q++) {
            // One run shows how exec of an unsigned program ends; more would
            // only add crash reports.
            if (strcmp(programs[p], "unsigned") == 0 && q > 0 && strcmp(ARCH, "arm64") == 0)
                break;
            snprintf(check, sizeof(check), "%s.%s", programs[p], questions[q]);
            ask(programs[p], questions[q], check, "");
        }
    }
}

// R263: who receives the exception message of a program only its author signed.
static void exceptions(void)
{
    ask("adhoc", "exceptions", "adhoc.exception", "");
    ask("runtime", "exceptions", "runtime.exception", "");
}

// R264: entitlement keys.
static void keys(const char *self)
{
    static const struct {
        const char *program;
        const char *key;
    } cases[] = {
        {"key-jit", "com.apple.security.cs.allow-jit"},
        {"key-debuggable", "com.apple.security.get-task-allow"},
        {"key-no-validation", "com.apple.security.cs.disable-library-validation"},
        {"key-private", "com.apple.private.security.no-sandbox"},
        {"key-private-made-up", "com.apple.private.graphyx-probe"},
        {"key-task-for-pid", "task_for_pid-allow"},
        {"key-other", "org.graphyx.probe.key"},
    };
    char check[96];

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        entitled_copy(self, cases[i].program, cases[i].key, "<true/>");
        snprintf(check, sizeof(check), "%s.flags", cases[i].program);
        ask(cases[i].program, "flags", check, "");
        snprintf(check, sizeof(check), "%s.entitlements", cases[i].program);
        ask(cases[i].program, "entitlements", check, cases[i].key);
    }
    // With the key for it, MAP_JIT under the runtime flag.
    {
        char *argv[] = {
            "/usr/bin/codesign", "-f",      "-s", "-", "-o", "runtime", "--entitlements",
            "key-jit.plist",     "key-jit", NULL};

        probe_note("key-jit.codesign-runtime", "status=0x%x", run(argv, environ, 1));
        ask("key-jit", "mmap-jit", "key-jit.runtime.mmap-jit", "");
    }
}

// R265: libraries, a set-user-ID copy and scripts.
static void loading(void)
{
    char *compile[] = {"/usr/bin/xcrun",  "clang", "-arch", ARCH, "-dynamiclib", "-o",
                       "lib-adhoc.dylib", "lib.c", NULL};
    char script[1200], directory[1024];
    gid_t groups[64];
    int count, status;

    write_text("lib.c", "int probe_library_mark = 1;\n");
    remember("lib-adhoc.dylib");
    status = run(compile, environ, 1);
    probe_note("library.compile", "status=0x%x", status);
    if (status == 0) {
        copy_file("lib-adhoc.dylib", "lib-unsigned.dylib", 0700);
        codesign("lib-adhoc", "lib-adhoc.dylib", "-f", "-s", "-", NULL);
        codesign("lib-unsigned", "lib-unsigned.dylib", "--remove-signature", NULL, NULL, NULL);

        ask("adhoc", "dlopen", "adhoc.dlopen-adhoc", "./lib-adhoc.dylib");
        ask("adhoc", "dlopen", "adhoc.dlopen-unsigned", "./lib-unsigned.dylib");
        ask("runtime", "dlopen", "runtime.dlopen-adhoc", "./lib-adhoc.dylib");
        ask("runtime", "dlopen", "runtime.dlopen-unsigned", "./lib-unsigned.dylib");
        ask_with("adhoc", "inserted", "adhoc.dyld-insert", "", "./lib-adhoc.dylib");
        ask_with("runtime", "inserted", "runtime.dyld-insert", "", "./lib-adhoc.dylib");
    }

    // A set-user-ID copy whose owner is the user who runs the probe: the kernel
    // changes no identity for it, so this line is the same question as
    // adhoc.dyld-insert and says only whether the bit alone changes anything.
    // Nobody but the owner may run it, and it is removed as soon as it answered.
    copy_file("adhoc", "setuid-self", 0700);
    if (chmod("setuid-self", 04700) == 0)
        ask_with("setuid-self", "inserted", "setuid-self.dyld-insert", "", "./lib-adhoc.dylib");
    else
        probe_ret("setuid-self.chmod", -1, errno);
    (void)unlink("setuid-self");

    // A set-group-ID copy in another group of the same user: here the kernel
    // does change the group, which is what a set-ID program is. Owner only.
    count = getgroups((int)(sizeof(groups) / sizeof(groups[0])), groups);
    status = -1;
    for (int i = 0; i < count; i++) {
        if (groups[i] != getgid() && groups[i] != getegid()) {
            status = i;
            break;
        }
    }
    if (status < 0) {
        probe_note("setgid.dyld-insert", "skipped=no-other-group");
    }
    else {
        copy_file("adhoc", "setgid", 0700);
        if (chown("setgid", (uid_t)-1, groups[status]) == 0 && chmod("setgid", 02700) == 0)
            ask_with("setgid", "inserted", "setgid.dyld-insert", "", "./lib-adhoc.dylib");
        else
            probe_ret("setgid.chown-chmod", -1, errno);
        (void)unlink("setgid");
    }

    // A script whose interpreter is the ad hoc copy, and one whose interpreter
    // may not be executed. The kernel splits the first line at a blank and reads
    // no more than 512 bytes of it, so a work directory it cannot name is skipped.
    must(getcwd(directory, sizeof(directory)) != NULL, "getcwd");
    if (strchr(directory, ' ') != NULL || strchr(directory, '\t') != NULL ||
        strlen(directory) > 400) {
        probe_note("script.adhoc-interpreter", "skipped=path");
        probe_note("script.interpreter-without-x", "skipped=path");
        return;
    }
    snprintf(script, sizeof(script), "#!%s/adhoc --script\n", directory);
    write_text("script", script);
    must(chmod("script", 0700) == 0, "chmod the script");
    ask("script", "flags", "script.adhoc-interpreter", "");
    copy_file("adhoc", "plain-file", 0600);
    snprintf(script, sizeof(script), "#!%s/plain-file --script\n", directory);
    write_text("script-plain", script);
    must(chmod("script-plain", 0700) == 0, "chmod the script");
    ask("script-plain", "flags", "script.interpreter-without-x", "");
}

// R266: what decides whether a key stops the program: its name or its value.
static void values(const char *self)
{
    static const struct {
        const char *program;
        const char *key;
        const char *value;
    } cases[] = {
        {"value-other-false", "org.graphyx.probe.key", "<false/>"},
        {"value-other-empty", "org.graphyx.probe.key", "<string></string>"},
        {"value-long-id-empty", "com.apple.application-identifier", "<string></string>"},
        {"value-long-id", "com.apple.application-identifier", "<string>org.graphyx.probe</string>"},
        {"value-id", "application-identifier", "<string>org.graphyx.probe</string>"},
        {"value-groups", "keychain-access-groups",
         "<array><string>org.graphyx.probe</string></array>"},
        {"value-team", "com.apple.developer.team-identifier", "<string>GRAPHYX000</string>"},
        {"value-security-made-up", "com.apple.security.graphyx-probe", "<true/>"},
        {"value-app-groups", "com.apple.security.application-groups",
         "<array><string>org.graphyx.probe</string></array>"},
        {"value-debugger", "com.apple.security.cs.debugger", "<true/>"},
        {"value-unsigned-memory", "com.apple.security.cs.allow-unsigned-executable-memory",
         "<true/>"},
        {"value-dyld", "com.apple.security.cs.allow-dyld-environment-variables", "<true/>"},
        {"value-page-protection", "com.apple.security.cs.disable-executable-page-protection",
         "<true/>"},
    };
    char check[96];

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        entitled_copy(self, cases[i].program, cases[i].key, cases[i].value);
        snprintf(check, sizeof(check), "%s.flags", cases[i].program);
        ask(cases[i].program, "flags", check, "");
    }
}

// R267: whether another program receives the exception message.
static void other_programs(const char *self)
{
    char *adhoc[] = {"/usr/bin/codesign",       "-f",          "-s", "-", "-i",
                     "org.graphyx.probe.other", "adhoc-other", NULL};
    char *runtime[] = {
        "/usr/bin/codesign", "-f", "-s", "-", "-o", "runtime", "-i", "org.graphyx.probe.other",
        "runtime-other",     NULL};

    copy_file(self, "adhoc-other", 0700);
    probe_note("adhoc-other.codesign", "status=0x%x", run(adhoc, environ, 1));
    copy_file(self, "runtime-other", 0700);
    probe_note("runtime-other.codesign", "status=0x%x", run(runtime, environ, 1));
    ask("adhoc", "exceptions-of", "adhoc.exception-of-adhoc", "./adhoc-other");
    ask("adhoc", "exceptions-of", "adhoc.exception-of-runtime", "./runtime-other");
    ask("runtime", "exceptions-of", "runtime.exception-of-runtime", "./runtime-other");
}

// R268: code made while it runs, and a page changed in the file after signing.
static void pages(const char *self)
{
    off_t place = (off_t)((uintptr_t)after_text - (uintptr_t)&_mh_execute_header) + 256;
    unsigned char byte = 0;
    int file;

    ask("adhoc", "run-made", "adhoc.run-made", "");
    ask("runtime", "run-made", "runtime.run-made", "");

    // The function is a few bytes at the start of its page; the byte changed is
    // filling behind it, so what the function does stays the same.
    copy_file(self, "changed", 0700);
    codesign("changed", "changed", "-f", "-s", "-", NULL);
    file = open("changed", O_RDWR);
    must(file >= 0 && pread(file, &byte, 1, place) == 1, "read the copy");
    byte ^= 1;
    must(pwrite(file, &byte, 1, place) == 1 && close(file) == 0, "change the copy");
    ask("changed", "changed", "changed.page", "");
}

// R269: entitlements in one form alone, as older signers wrote them, and in two forms
// that differ. "form-none" and "form-both" show that the signer here is in order.
static void forms(void)
{
#define FREE_KEY "com.apple.security.get-task-allow"
#define OTHER_KEY "org.graphyx.probe.key"
    static const struct {
        const char *program, *xml_key, *der_key;
        int der_value;
    } cases[] = {
        {"form-none", NULL, NULL, 0},
        {"form-both", FREE_KEY, FREE_KEY, 1},
        {"form-xml", FREE_KEY, NULL, 0},
        {"form-der", NULL, FREE_KEY, 1},
        {"form-xml-other", OTHER_KEY, NULL, 0},
        {"form-der-other", NULL, OTHER_KEY, 1},
        {"form-differ-der", FREE_KEY, OTHER_KEY, 1},
        {"form-differ-xml", OTHER_KEY, FREE_KEY, 1},
        {"form-differ-value", FREE_KEY, FREE_KEY, 0},
    };
    static unsigned char file[1 << 20];
    int in = open("adhoc", O_RDONLY);
    ssize_t size = in >= 0 ? read(in, file, sizeof(file)) : -1;

    must(size > 0 && (size_t)size < sizeof(file), "read the signed copy");
    close(in);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        unsigned char der[128], *result;
        size_t der_length = 0, length = 0;
        char xml[256], check[96];
        int out;

        if (cases[i].xml_key != NULL)
            snprintf(xml, sizeof(xml),
                     "<plist version=\"1.0\"><dict><key>%s</key><true/></dict></plist>\n",
                     cases[i].xml_key);
        if (cases[i].der_key != NULL)
            der_length = der_boolean(der, sizeof(der), cases[i].der_key, cases[i].der_value);
        result = resign(file, (size_t)size, cases[i].xml_key != NULL ? xml : NULL,
                        der_length != 0 ? der : NULL, der_length, &length);
        probe_note(cases[i].program, "signed=%d", result != NULL);
        if (result == NULL)
            continue;
        out = open(remember(cases[i].program), O_WRONLY | O_CREAT | O_EXCL, 0700);
        must(out >= 0 && write(out, result, length) == (ssize_t)length, "write a signed copy");
        close(out);
        free(result);
        snprintf(check, sizeof(check), "%s.flags", cases[i].program);
        ask(cases[i].program, "flags", check, "");
        snprintf(check, sizeof(check), "%s.entitlements", cases[i].program);
        ask(cases[i].program, "entitlements", check,
            cases[i].xml_key != NULL   ? cases[i].xml_key
            : cases[i].der_key != NULL ? cases[i].der_key
                                       : FREE_KEY);
    }
}

int main(int argc, char **argv)
{
    static const int signals[] = {SIGINT,  SIGTERM, SIGHUP, SIGQUIT, SIGPIPE,
                                  SIGALRM, SIGSEGV, SIGBUS, SIGABRT};
    char self[1024];
    uint32_t size = sizeof(self);

    if (argc >= 4 && strcmp(argv[1], "--answer") == 0)
        return answer(argc, argv);
    // As an interpreter: "--script", the script's path, then what the script was
    // given. The flags of this process are the answer.
    if (argc >= 3 && strcmp(argv[1], "--script") == 0) {
        char name[96];

        probe_note(argc > 5 ? argv[5] : "script", "interpreter-ran=1 arguments=%d", argc);
        snprintf(name, sizeof(name), "%s.flags", argc > 5 ? argv[5] : "script");
        return answer_flags(name);
    }

    probe_enter(argc, argv);
    // codesign and the compiler take longer than the runner's usual limit.
    alarm(240);
    must(_NSGetExecutablePath(self, &size) == 0, "the probe's own path");
    atexit(remove_made);
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
        signal(signals[i], leave);
    probe_note("arch", "%s", ARCH);

    memory(self);
    exceptions();
    keys(self);
    loading();
    values(self);
    other_programs(self);
    pages(self);
    forms();
    return 0;
}
