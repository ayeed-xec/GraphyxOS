/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Job control of an interactive /bin/sh, from the user's side of the terminal: keys go
 * in, the display comes back, and the kernel is asked which process group is in the
 * foreground and which processes are stopped (ADR-202). The checks of keys and process
 * groups run on the console too, whose display goes to the serial port and is not read.
 *
 * Nothing here waits for a fixed time: SOON gives a condition as long as a slow
 * emulator may need, and goes on as soon as it holds.
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/proc.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <util.h>

#include "check.h"

#define PROMPT "ready> "
#define CTRL_C "\x03"
#define CTRL_Z "\x1a"
#define CTRL_BACKSLASH "\x1c"
#define LIMIT_MS 30000

static int terminal; /* the master side, or the console */
static int is_console;
static pid_t shell;
/* What the terminal shows. The answer to the last command starts at `mark`. */
static char screen[32768];
static size_t shown;
static size_t mark;

static long now_ms(void)
{
    return (long)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000);
}

/* Reads what the terminal shows, for 10 ms at most. */
static void pump(void)
{
    struct pollfd ready = {terminal, POLLIN, 0};
    ssize_t n;

    if (is_console || terminal < 0) {
        usleep(10000);
        return;
    }
    if (poll(&ready, 1, 10) <= 0)
        return;
    if (shown > sizeof(screen) / 2 && mark > shown / 2) {
        memmove(screen, screen + mark, shown - mark);
        shown -= mark;
        mark = 0;
    }
    n = read(terminal, screen + shown, sizeof(screen) - 1 - shown);
    if (n <= 0) {
        usleep(10000);
        return;
    }
    shown += (size_t)n;
    screen[shown] = '\0';
}

#define SOON(condition)                                                                            \
    do {                                                                                           \
        long limit = now_ms() + LIMIT_MS;                                                          \
        while (!(condition) && now_ms() < limit)                                                   \
            pump();                                                                                \
        if (now_ms() >= limit)                                                                     \
            printf("job-control: the terminal shows: %s\n", screen + mark);                        \
        CHECK(condition);                                                                          \
    } while (0)

static int shows(const char *text)
{
    return strstr(screen + mark, text) != NULL;
}

static void type(const char *keys)
{
    mark = shown;
    if (is_console) {
        for (; *keys != '\0'; keys++)
            CHECK(ioctl(terminal, TIOCSTI, keys) == 0);
    }
    else if (write(terminal, keys, strlen(keys)) != (ssize_t)strlen(keys)) {
        /* Every later check needs the shell. */
        printf("job-control: the shell left its terminal\n");
        CHECK(0);
        exit(finish("job-control"));
    }
}

/* Types keys after which the shell asks for the next command. */
static void prompt_after(const char *keys)
{
    type(keys);
    SOON(shows(PROMPT));
}

/* Whether the answer to the last command has the text; what it was if it has not. */
static int said(const char *text)
{
    if (shows(text))
        return 1;
    printf("job-control: wanted \"%s\": %s\n", text, screen + mark);
    return 0;
}

/* Runs a command line; whether its output has the text, which the line has not. */
static int answers(const char *line, const char *text)
{
    char keys[256];

    snprintf(keys, sizeof(keys), "%s\r", line);
    prompt_after(keys);
    return said(text);
}

/* Whether the shell has said so since the last command, or says it before the next. */
static int notifies(const char *text)
{
    size_t from = mark;

    if (shows(text))
        return 1;
    prompt_after("\r");
    mark = from;
    return said(text);
}

static struct kinfo_proc list[1024];

static int processes(int kind, int id)
{
    int name[] = {CTL_KERN, KERN_PROC, kind, id};
    size_t size = sizeof(list);

    if (sysctl(name, 4, list, &size, NULL, 0) != 0) {
        printf("job-control: kern.proc: %s\n", strerror(errno));
        return 0;
    }
    return (int)(size / sizeof(list[0]));
}

/* The process group in the foreground of the shell's terminal. */
static pid_t foreground(void)
{
    return processes(KERN_PROC_PID, shell) == 1 ? list[0].kp_eproc.e_tpgid : -1;
}

/* How many processes of the group live; with `stopped`, how many are stopped. */
static int members(pid_t group, int stopped)
{
    int n = processes(KERN_PROC_PGRP, group);
    int found = 0;

    for (int i = 0; i < n; i++)
        found += stopped ? list[i].kp_proc.p_stat == SSTOP : list[i].kp_proc.p_stat != SZOMB;
    return found;
}

static int running(pid_t group, int count)
{
    return members(group, 0) == count && members(group, 1) == 0;
}

static int stopped(pid_t group, int count)
{
    return members(group, 0) == count && members(group, 1) == count;
}

/* The shell's children, those it has not waited for among them, and the newest. */
static int children(pid_t *newest)
{
    int n = processes(KERN_PROC_ALL, 0);
    int found = 0;

    for (int i = 0; i < n; i++) {
        if (list[i].kp_eproc.e_ppid != shell)
            continue;
        found++;
        if (newest != NULL && (found == 1 || list[i].kp_proc.p_pid > *newest))
            *newest = list[i].kp_proc.p_pid;
    }
    return found;
}

/* Whether the group is `count` running processes, all of them this program by now. */
static int runs(pid_t group, const char *program, int count)
{
    if (!running(group, count))
        return 0;
    for (int i = processes(KERN_PROC_PGRP, group); i-- > 0;)
        if (strcmp(list[i].kp_proc.p_comm, program) != 0)
            return 0;
    return 1;
}

/* Starts a job of `count` processes of a program in the foreground, and gives its
 * process group. */
static pid_t start(const char *line, const char *program, int count)
{
    char keys[256];
    pid_t before = foreground();
    pid_t group;

    snprintf(keys, sizeof(keys), "%s\r", line);
    type(keys);
    SOON((group = foreground()) > 0 && group != before && runs(group, program, count));
    return group;
}

/* The same for one process in the background. */
static pid_t start_background(const char *line, const char *program)
{
    char keys[256];
    pid_t newest = 0;
    int before = children(NULL);

    snprintf(keys, sizeof(keys), "%s &\r", line);
    type(keys);
    SOON(children(&newest) == before + 1 && runs(newest, program, 1));
    if (!is_console)
        SOON(shows(PROMPT));
    return newest;
}

static void run_shell(void)
{
    char *const environment[] = {
        "PATH=/usr/bin:/bin", "HOME=/private/tmp", "TERM=dumb", "PS1=" PROMPT, NULL,
    };
    char *const arguments[] = {"sh", "-i", NULL};

    chdir("/private/tmp");
    execve("/bin/sh", arguments, environment);
    _exit(127);
}

static void open_window(void)
{
    struct winsize size = {24, 200, 0, 0};

    is_console = 0;
    shown = mark = 0;
    screen[0] = '\0';
    shell = forkpty(&terminal, NULL, NULL, &size);
    if (shell == 0)
        run_shell();
    CHECK(shell > 0);
    SOON(shows(PROMPT));
}

/* What the shell ended with, once it has. */
static int shell_status(void)
{
    int status = -1;

    /* The second call, for the check, finds no child and leaves the status alone. */
    SOON(waitpid(shell, &status, WNOHANG) != 0);
    return status;
}

static void leave_window(void)
{
    int status;

    type("exit\r");
    status = shell_status();
    CHECK(WIFEXITED(status));
    close(terminal);
}

/* Which process group each key reaches, and which has the terminal. */
static void check_keys(void)
{
    pid_t background, job, next;

    SOON(foreground() == shell);
    CHECK(getpgid(shell) == shell && getsid(shell) == shell);

    background = start_background("sleep 1000", "sleep");
    CHECK(background != shell && foreground() == shell);

    job = start("sleep 1000 | sleep 1000", "sleep", 2);
    CHECK(job != background);
    type(CTRL_Z);
    SOON(foreground() == shell && stopped(job, 2));
    CHECK(running(background, 1));

    type("fg\r");
    SOON(foreground() == job && running(job, 2));
    type(CTRL_Z);
    SOON(foreground() == shell && stopped(job, 2));

    type("bg\r");
    SOON(running(job, 2));
    CHECK(foreground() == shell);

    /* At the prompt the keys are for the line that is typed. A key that the shell was
     * just given is lost with that line when Ctrl-C arrives, so one goes first. */
    type(CTRL_C);
    type(CTRL_BACKSLASH);
    type(CTRL_Z);
    type("\r");
    type("fg %2\r");
    SOON(foreground() == job && running(job, 2));
    CHECK(running(background, 1));
    type(CTRL_C);
    SOON(foreground() == shell && members(job, 0) == 0);

    next = start("sleep 1000 | sleep 1000", "sleep", 2);
    type(CTRL_BACKSLASH);
    SOON(foreground() == shell && members(next, 0) == 0);
    CHECK(running(background, 1));

    type("fg\r");
    SOON(foreground() == background);
    type(CTRL_C);
    SOON(foreground() == shell && members(background, 0) == 0);
    SOON(children(NULL) == 0);
}

/* What the shell says about its jobs, and the names it takes for them. */
static void check_jobs(void)
{
    char want[64];
    pid_t first, second, third;

    CHECK(answers("case $- in *i*m* | *m*i*) echo controls $((40 + 2));; esac", "controls 42"));

    /* The number and the process of a new background job, as POSIX has it. */
    first = start_background("sleep 1001", "sleep");
    snprintf(want, sizeof(want), "[1] %d\r\n", first);
    CHECK(said(want));
    snprintf(want, sizeof(want), "last=%d", first);
    CHECK(answers("echo last=$!", want));

    second = start("sleep 1002", "sleep", 1);
    prompt_after(CTRL_Z);
    CHECK(said("[2] + Suspended"));
    CHECK(said("sleep 1002"));
    CHECK(answers("echo status=$?", "status=146"));
    third = start("sleep 1003", "sleep", 1);
    prompt_after(CTRL_Z);

    CHECK(answers("jobs", "[1]   Running"));
    CHECK(said("[2] - Suspended"));
    CHECK(said("[3] + Suspended"));
    snprintf(want, sizeof(want), "[1]   %d Running", first);
    CHECK(answers("jobs -l", want));
    snprintf(want, sizeof(want), "\n%d\r\n%d\r\n%d\r\n", first, second, third);
    CHECK(answers("jobs -p", want));
    CHECK(answers("jobs -s", want));
    snprintf(want, sizeof(want), "\n%d\r\n", second);
    CHECK(answers("jobs -p %-", want));
    CHECK(answers("jobs -p '%?1002'", want));
    snprintf(want, sizeof(want), "\n%d\r\n", third);
    CHECK(answers("jobs -p %%", want));
    CHECK(answers("jobs -p %+", want));
    CHECK(answers("jobs -p %3", want));
    CHECK(answers("jobs -p '%sleep 1003'", want));
    CHECK(answers("jobs %sleep", "ambiguous"));
    CHECK(answers("jobs %9", "No such job"));

    CHECK(answers("bg %-", "[2] sleep 1002"));
    SOON(running(second, 1));
    type("fg '%?1003'\r");
    SOON(foreground() == third && running(third, 1));
    CHECK(said("\nsleep 1003\r\n"));
    prompt_after(CTRL_C);
    CHECK(answers("echo status=$?", "status=130"));

    CHECK(answers("kill %2; wait %2; echo status=$?", "status=143"));
    CHECK(said("[2]   Terminated"));
    prompt_after("kill -STOP %1\r");
    SOON(stopped(first, 1));
    CHECK(notifies("[1] + Suspended (signal)"));
    prompt_after("kill -CONT %1\r");
    SOON(running(first, 1));
    CHECK(answers("jobs", "[1] + Running"));
    prompt_after("kill -KILL %1\r");
    SOON(members(first, 0) == 0);
    CHECK(notifies("[1]   Killed"));

    CHECK(answers("sh -c 'exit 3' & wait $!; echo status=$?", "status=3"));
    CHECK(said("   Done(3)"));
    CHECK(answers("true & wait; echo status=$?", "status=0"));
    third = start("sleep 1004", "sleep", 1);
    prompt_after(CTRL_BACKSLASH);
    CHECK(said("Quit"));
    CHECK(answers("echo status=$?", "status=131"));
    CHECK(children(NULL) == 0);

    /* A stopped job is spoken of once before the shell leaves it behind. */
    third = start("sleep 1005", "sleep", 1);
    prompt_after(CTRL_Z);
    CHECK(answers("exit", "You have stopped jobs."));
    prompt_after("kill -KILL %1\r");
    SOON(members(third, 0) == 0);
}

/* Whether the line editor has the terminal. Before that, a key that makes a signal
 * throws away what was typed ahead. */
static int editing(void)
{
    struct termios modes;

    return tcgetattr(terminal, &modes) == 0 && (modes.c_lflag & ICANON) == 0;
}

/* Signals while a line is typed do not end the shell, nor lose the line. */
static void check_prompt(void)
{
    SOON(editing());
    type("echo kept $((40 +");
    SOON(shows("(40 +"));
    for (int i = 0; i < 20; i++) {
        type(CTRL_BACKSLASH);
        pump();
    }
    CHECK(answers(" 2))", "kept 42"));
    /* What was typed before a wait command is not for it. */
    CHECK(answers("sleep 1 & wait; echo status=$?", "status=0"));
    prompt_after("trap 'echo caught' USR1\r");
    for (int i = 0; i < 20; i++) {
        kill(shell, SIGUSR1);
        pump();
    }
    CHECK(answers("echo alive $((40 + 2))", "alive 42"));
    prompt_after("trap - USR1\r");
}

/* A key that ends or stops one command of a loop or a script is for all of it. */
static void check_compound(void)
{
    static const char *const loops[] = {
        "for i in 1 2; do echo turn $((40 + i)); sleep 1006; done",
        "while true; do echo turn $((41 + n)); n=1; sleep 1006 | sleep 1006; done",
    };
    pid_t job;

    for (int i = 0; i < 2; i++) {
        job = start(loops[i], "sleep", i + 1);
        CHECK(said("turn 41"));
        prompt_after(CTRL_Z);
        CHECK(!shows("turn 42") && stopped(job, i + 1));
        CHECK(answers("echo status=$?", "status=146"));
        prompt_after("kill -KILL %%\r");
        SOON(members(job, 0) == 0);
    }
    CHECK(answers("sh -c 'kill -QUIT $$; echo lived $((40 + 2))'", "Quit"));
    CHECK(!shows("lived 42"));
    CHECK(answers("echo status=$?", "status=131"));
}

/* A shell in a shell has job control of its own, and gives the terminal back. */
static void check_nested(void)
{
    pid_t inner, job;

    inner = start("PS1='inner> ' sh", "sh", 1);
    SOON(shows("inner> "));
    job = start("sleep 1000", "sleep", 1);
    CHECK(job != inner);
    type(CTRL_Z);
    SOON(foreground() == inner && stopped(job, 1));
    type("kill -KILL %1; suspended=1\r");
    SOON(members(job, 0) == 0);
    type("kill -STOP $$\r");
    SOON(foreground() == shell && stopped(inner, 1));
    type("fg\r");
    SOON(foreground() == inner && running(inner, 1));
    prompt_after("exit\r");
    CHECK(foreground() == shell && members(inner, 0) == 0);
}

/* Reading and writing the terminal from the background. */
static void check_background_io(void)
{
    pid_t job;

    prompt_after("/bin/job-control read &\r");
    SOON(children(&job) == 1 && stopped(job, 1));
    CHECK(answers("jobs", "Stopped (tty input)"));
    type("fg\r");
    SOON(foreground() == job && running(job, 1));
    type("typed later\r");
    SOON(shows("read: typed later\r\n") && shows(PROMPT));
    CHECK(answers("echo status=$?", "status=0"));

    type("sh -c 'echo wrote $((40 + 2))' &\r");
    SOON(shows("wrote 42") && shows(PROMPT));
    prompt_after("stty tostop\r");
    type("sh -c 'echo wrote $((40 + 3))' &\r");
    SOON(children(&job) == 1 && stopped(job, 1));
    CHECK(!shows("wrote 43"));
    CHECK(answers("jobs", "Stopped (tty output)"));
    CHECK(answers("fg", "wrote 43"));
    prompt_after("stty -tostop\r");
    CHECK(children(NULL) == 0);
}

/* A program that changes the terminal and is stopped or ended before it can put it
 * back leaves the shell and the next command with the modes they had. Its own come
 * back with it. */
static void check_modes(void)
{
    static const char *const programs[] = {"/bin/job-control raw", "/bin/job-control silent"};
    static const char as_before[] = "lflags: icanon isig iexten echo ";
    pid_t job;

    CHECK(answers("stty -a", as_before));
    for (int i = 0; i < 2; i++) {
        job = start(programs[i], "job-control", 1);
        SOON(shows("modes set"));
        prompt_after(CTRL_Z);
        CHECK(answers("stty -a", as_before));
        type("fg\r");
        SOON(foreground() == job && running(job, 1));
        SOON(shows(i == 0 ? "raw again" : "silent again"));
        kill(job, SIGKILL);
        SOON(shows(PROMPT));
        CHECK(answers("stty -a", as_before));
        job = start(programs[i], "job-control", 1);
        SOON(shows("modes set"));
        prompt_after(CTRL_C);
        CHECK(answers("stty -a", as_before));
    }
    /* What a program changed and left behind on purpose stays. */
    prompt_after("stty -echoctl\r");
    CHECK(answers("stty -a", "-echoctl"));
    job = start("sleep 1000", "sleep", 1);
    prompt_after(CTRL_C);
    CHECK(answers("stty -a", "-echoctl"));
    prompt_after("stty echoctl\r");
}

/* The commands that go with job control. */
static void check_commands(void)
{
    pid_t job;

    CHECK(answers("tty", "/dev/ttys"));
    CHECK(answers("tty < /dev/null", "not a tty"));
    CHECK(answers("stty size", "24 200"));
    CHECK(answers("/bin/kill -l", "TSTP"));
    CHECK(answers("nice -n 5 sh -c 'echo $(ps -o nice= -p $$) $((40 + 2))'", "5 42"));
    job = start_background("sleep 1000", "sleep");
    prompt_after("renice 7 $!\r");
    CHECK(getpriority(PRIO_PROCESS, job) == 7);
    prompt_after("/bin/kill -STOP $!\r");
    SOON(stopped(job, 1));
    prompt_after("killall -CONT sleep\r");
    SOON(running(job, 1));
    prompt_after("killall sleep\r");
    SOON(members(job, 0) == 0);
    CHECK(notifies("Terminated"));
    CHECK(answers("nohup sh -c 'echo $((40 + 2))'; cat nohup.out; rm nohup.out", "\n42\r\n"));
}

/* Nothing is lost among many jobs, and none is left unwaited for. */
static void check_many(void)
{
    pid_t job;
    long began, longest = 0;

    CHECK(answers("i=0; while [ $i -lt 40 ]; do sleep 0 & i=$((i+1)); done; wait; echo all $i",
                  "all 40\r\n"));
    prompt_after("\r");
    CHECK(children(NULL) == 0);
    CHECK(answers("jobs; echo none $((40 + 2))", "\nnone 42"));

    job = start("sleep 1000 | sleep 1000 | sleep 1000", "sleep", 3);
    for (int i = 0; i < 20; i++) {
        began = now_ms();
        prompt_after(CTRL_Z);
        if (now_ms() - began > longest)
            longest = now_ms() - began;
        CHECK(stopped(job, 3) && foreground() == shell);
        type("fg\r");
        SOON(foreground() == job && running(job, 3));
    }
    printf("job-control: from Ctrl-Z to the prompt: %ld ms at most\n", longest);
    prompt_after(CTRL_C);
    CHECK(children(NULL) == 0);
}

/* The terminal goes away, or the shell does. */
static void check_hangup(void)
{
    pid_t background, halted, kept, job;
    int status;

    open_window();
    background = start_background("sleep 1000", "sleep");
    halted = start("sleep 1000", "sleep", 1);
    prompt_after(CTRL_Z);
    prompt_after("nohup sleep 1000 > /dev/null &\r");
    SOON(children(&kept) == 3 && runs(kept, "sleep", 1));
    close(terminal);
    terminal = -1;
    status = shell_status();
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGHUP);
    SOON(members(background, 0) == 0 && members(halted, 0) == 0);
    CHECK(running(kept, 1));
    kill(kept, SIGKILL);

    /* The shell waits for a job when it happens. */
    open_window();
    background = start_background("sleep 1000", "sleep");
    job = start("sleep 1000", "sleep", 1);
    close(terminal);
    terminal = -1;
    status = shell_status();
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGHUP);
    SOON(members(background, 0) == 0 && members(job, 0) == 0);

    /* Its wait command is under way. */
    open_window();
    background = start_background("sleep 1000", "sleep");
    type("echo waiting; wait\r");
    SOON(shows("\nwaiting\r\n"));
    kill(shell, SIGHUP);
    status = shell_status();
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGHUP);
    SOON(members(background, 0) == 0);
    close(terminal);

    /* The shell cannot help: the kernel tells the group that nobody can continue. */
    open_window();
    background = start_background("sleep 1000", "sleep");
    halted = start("sleep 1000", "sleep", 1);
    prompt_after(CTRL_Z);
    kill(shell, SIGKILL);
    status = shell_status();
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    SOON(members(halted, 0) == 0);
    CHECK(running(background, 1));
    kill(background, SIGKILL);
    close(terminal);
}

/* The library's side of a pseudo-terminal. */
static void check_pseudo_terminal(void)
{
    struct winsize size = {30, 90, 0, 0}, seen = {0};
    char name[128], *from_fd;
    int master, slave, tty, status = -1;
    pid_t child;

    CHECK(openpty(&master, &slave, name, NULL, &size) == 0);
    CHECK(strncmp(name, "/dev/ttys", 9) == 0);
    from_fd = ttyname(slave);
    CHECK(from_fd != NULL && strcmp(from_fd, name) == 0);
    CHECK(ioctl(slave, TIOCGWINSZ, &seen) == 0 && seen.ws_row == 30 && seen.ws_col == 90);
    /* It is nobody's controlling terminal yet. */
    CHECK(tcgetpgrp(slave) == -1 && errno == ENOTTY);
    fflush(stdout);
    child = fork();
    if (child == 0) {
        close(master);
        if (login_tty(slave) != 0)
            _exit(1);
        tty = open("/dev/tty", O_RDWR);
        if (tty < 0 || tcgetsid(0) != getpid() || tcgetpgrp(tty) != getpid())
            _exit(2);
        /* A group of another session cannot have it. */
        if (tcsetpgrp(tty, getpgid(getppid())) == 0 || errno != EPERM)
            _exit(3);
        _exit(0);
    }
    close(slave);
    waitpid(child, &status, 0);
    if (status != 0)
        printf("job-control: login_tty: status 0x%x\n", status);
    CHECK(status == 0);
    close(master);
}

/* The console, as a session of its own: its shell leaves it to nobody, and the kernel
 * closes every descriptor on it, this program's among them. */
static void check_console(void)
{
    int fd, status;

    is_console = 1;
    fflush(stdout);
    shell = fork();
    if (shell == 0) {
        setsid();
        fd = open("/dev/console", O_RDWR);
        if (fd < 0 || login_tty(fd) != 0)
            _exit(126);
        run_shell();
    }
    terminal = open("/dev/console", O_RDWR | O_NOCTTY);
    check_keys();
    type("exit 7\r");
    status = shell_status();
    close(terminal);
    fd = open("/dev/console", O_RDWR | O_NOCTTY);
    dup2(fd, 1);
    dup2(fd, 2);
    if (fd > 2)
        close(fd);
    printf("\n");
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7);
}

/* What the shell runs for check_background_io. The kernel ends the read of a reader
 * that it stops with EINTR, whether or not the program caught a signal. */
static int read_line(void)
{
    char line[64];
    ssize_t n;

    do {
        n = read(0, line, sizeof(line));
    } while (n < 0 && errno == EINTR);
    if (n <= 0)
        return 1;
    printf("read: %.*s", (int)n, line);
    return 0;
}

static volatile sig_atomic_t continued;

static void on_continue(int signal)
{
    (void)signal;
    continued = 1;
}

/* What the shell runs for check_modes: a program that never puts the modes back. */
static int change_modes(int raw)
{
    struct termios modes;
    sigset_t mask, before;

    signal(SIGCONT, on_continue);
    sigemptyset(&mask);
    sigaddset(&mask, SIGCONT);
    sigprocmask(SIG_BLOCK, &mask, &before);
    tcgetattr(0, &modes);
    modes.c_lflag &= raw ? ~(tcflag_t)(ICANON | ECHO) : ~(tcflag_t)ECHO;
    tcsetattr(0, TCSADRAIN, &modes);
    printf("modes set\n");
    fflush(stdout);
    for (;;) {
        while (!continued)
            sigsuspend(&before);
        continued = 0;
        tcgetattr(0, &modes);
        if ((modes.c_lflag & ECHO) != 0)
            printf("other modes\n");
        else
            printf("%s again\n", (modes.c_lflag & ICANON) != 0 ? "silent" : "raw");
        fflush(stdout);
    }
}

/* A shell and its child both give the child its process group, and either may be the first.
 * There is one group then, and a key for the foreground reaches the child (ADR-275). The
 * child sleeps first, and its shell makes the group about when the last child woke up, so
 * that the one interrupts the other. */
static int new_groups(void)
{
    const char key = CTRL_C[0];
    uint64_t *const woke =
        mmap(NULL, sizeof(*woke), PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    uint64_t wait = 200000;
    int missed = 0;

    if (woke == MAP_FAILED)
        return 1;
    signal(SIGINT, SIG_IGN);
    signal(SIGTTOU, SIG_IGN);
    for (int i = 0; i < 1000 && missed < 3; i++) {
        uint64_t begin;
        long limit;
        int status;
        pid_t child = fork();

        if (child == 0) {
            usleep(200);
            *woke = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            setpgid(0, 0);
            tcsetpgrp(0, getpid());
            signal(SIGINT, SIG_DFL);
            for (;;)
                pause();
        }
        if (child < 0)
            return 1;
        begin = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        while (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + 40000 < begin + wait + i % 50 * 1000)
            continue;
        setpgid(child, child);
        tcsetpgrp(0, child);
        /* One that came before the child was ready for it is lost, so there are more. */
        limit = now_ms() + LIMIT_MS / 10;
        while (waitpid(child, &status, WNOHANG) == 0) {
            if (now_ms() > limit) {
                missed++;
                kill(child, SIGKILL);
                waitpid(child, &status, 0);
                break;
            }
            ioctl(0, TIOCSTI, &key);
            usleep(200);
        }
        tcsetpgrp(0, getpid());
        if (*woke > begin && *woke - begin < 5000000)
            wait = *woke - begin;
    }
    return missed;
}

static void check_new_groups(void)
{
    int master;
    int status = -1;
    pid_t child;

    fflush(stdout);
    child = forkpty(&master, NULL, NULL, NULL);
    if (child == 0)
        _exit(new_groups());
    CHECK(child > 0);
    terminal = master;
    is_console = 0;
    shown = mark = 0;
    while (waitpid(child, &status, WNOHANG) == 0) {
        shown = mark = 0;
        pump();
    }
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    close(master);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "read") == 0)
        return read_line();
    if (argc == 2)
        return change_modes(strcmp(argv[1], "raw") == 0);
    setvbuf(stdout, NULL, _IOLBF, 0);

    check_pseudo_terminal();
    check_new_groups();
    open_window();
    check_keys();
    leave_window();
    open_window();
    check_jobs();
    check_prompt();
    check_compound();
    check_nested();
    check_background_io();
    check_modes();
    check_commands();
    check_many();
    leave_window();
    check_hangup();
    check_console();
    return finish("job-control");
}
