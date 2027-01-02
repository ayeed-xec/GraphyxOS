// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A job beside the window server's (Tests/boot/smoke-windowserver-display.sh). As root it makes the
// place of the epoch file, and kills the server whenever the programs with the windows, which are
// an ordinary user's, say so. launchd starts the next server; nobody here helps.

#include <errno.h>
#include <fcntl.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "programs.h"
#include "roles.h"
#include "scene.h"
#include "ws_port_client.h"
#include "ws_port_message.h"

#define SERVICE "org.graphyx.windowserver"
#define DIRECTORY "/private/var/run/windowserver"
#define SERVER_USER 88
#define USER 1001

// The programs' ends of two pipes, as this program is given them when it runs as the programs.
enum { TO_ROOT = 3, FROM_ROOT = 4 };

// ---- the programs ----

static mach_port_t look_up(void)
{
    mach_port_t service = MACH_PORT_NULL;
    return bootstrap_look_up(bootstrap_port, SERVICE, &service) == KERN_SUCCESS ? service
                                                                                : MACH_PORT_NULL;
}

static void server_kill(void)
{
    char answer = 0;
    CHECK(write(TO_ROOT, "k", 1) == 1);
    CHECK(read(FROM_ROOT, &answer, 1) == 1 && answer == 'k');
}

static mach_port_t service_right(void *context)
{
    (void)context;
    return look_up();
}

// Before this user is the console's: who asks hears that it may not.
static void programs_wait(void)
{
    char answer = 0;
    struct ws_port_client *client =
        ws_port_client_create(&(struct ws_port_client_config){NULL, service_right});
    CHECK(client != NULL);
    for (int i = 0; i < 6000 && ws_port_client_status(client) != WS_ERR_NOT_OWNER; i++) {
        while (ws_port_client_turn(client))
            ;
        usleep(5000);
    }
    CHECK(ws_port_client_status(client) == WS_ERR_NOT_OWNER);
    ws_port_client_destroy(client);
    CHECK(write(TO_ROOT, "c", 1) == 1);
    CHECK(read(FROM_ROOT, &answer, 1) == 1 && answer == 'c');
}

static int programs_play(void)
{
    CHECK(setgid(USER) == 0 && setuid(USER) == 0 && geteuid() == USER);
    CHECK(open(DIRECTORY "/epoch", O_RDONLY) < 0 && errno == EACCES); // the key is the server's
    CHECK(open(DIRECTORY "/order", O_RDONLY) < 0 && errno == EACCES);
    service_find = look_up;
    memory_other = memory_of_surface;
    programs_wait();
    programs_connect();
    struct ws_rect screen = scene_display();
    if (screen.width == 0)
        return 1;
    scene_start(screen);
    scene_look(1, screen, 2);

    // Nobody draws: the next server gets the windows back, and the picture with them.
    const uint64_t start = ws_port_now();
    server_kill();
    UNTIL(P[0].restores == 2 && P[1].restores == 2 && all_ended());
    printf("display: the windows were back %llu ms after the server was killed\n",
           (unsigned long long)(ws_port_now() - start) / 1000000);
    scene_look(1, screen, 2);

    // Whoever comes back first, the small window stays in front of the large one.
    for (size_t late = 0; late < PROGRAMS; late++) {
        const size_t restores = P[0].restores + 1;
        program_hold(late);
        server_kill();
        UNTIL(P[0].restores == restores && P[1].restores == restores && all_ended());
        scene_look(1, screen, 2);
    }

    // Under load: both programs draw all the time. Three of four servers are killed with frames of
    // theirs on the way, and the fourth as soon as it is there, perhaps before it is one.
    for (uint32_t i = 0; i < 80; i++) {
        scene_small.x = 101 + (int32_t)(i * 7 % 90);
        scene_paint(0, 10 + i, screen);
        scene_paint(1, 60 + i, scene_small);
        if (i % 20 == 19)
            server_kill();
        if (i % 5 == 4) {
            UNTIL(all_ready());
            server_kill();
        }
        else
            scene_stay(i % 7 * 9);
    }
    scene_paint(0, 1, screen);
    scene_paint(1, 3, scene_small);
    UNTIL(all_ready() && all_ended());
    CHECK(P[0].restores >= 18 && P[1].restores >= 18);
    scene_look(1, screen, 3);
    programs_stop();
    return failures != 0;
}

// ---- root ----

// The process of a user with that program, 0 for none, -1 for more than one.
static pid_t process_find(const char *name, uid_t user)
{
    static struct kinfo_proc all[256];
    int what[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t size = sizeof all;
    pid_t found = 0;
    if (sysctl(what, 3, all, &size, NULL, 0) != 0)
        return -1;
    for (size_t i = 0; i < size / sizeof *all; i++) {
        if (strcmp(all[i].kp_proc.p_comm, name) == 0 && all[i].kp_eproc.e_ucred.cr_uid == user &&
            all[i].kp_proc.p_stat != SZOMB)
            found = found == 0 ? all[i].kp_proc.p_pid : -1;
    }
    return found;
}

static pid_t server_wait(pid_t not )
{
    for (int i = 0; i < 6000; i++) {
        pid_t server = process_find("WindowServer", SERVER_USER);
        if (server > 0 && server != not )
            return server;
        usleep(5000);
    }
    CHECK(!"launchd starts a window server");
    return 0;
}

struct file {
    uint32_t words[4]; // the third is the epoch
    uint8_t key[32];
    uint8_t check[32];
};

static bool file_read(struct file *out)
{
    struct stat about;
    int fd = open(DIRECTORY "/epoch", O_RDONLY);
    bool good = fd >= 0 && fstat(fd, &about) == 0 && about.st_uid == SERVER_USER &&
                (about.st_mode & 07777) == 0600 && about.st_size == sizeof *out &&
                read(fd, out, sizeof *out) == sizeof *out;
    if (fd >= 0)
        close(fd);
    return good;
}

static void run(const char *const *arguments)
{
    extern char **environ;
    int status = -1;
    pid_t child;
    CHECK(posix_spawn(&child, arguments[0], NULL, NULL, (char *const *)arguments, environ) == 0 &&
          waitpid(child, &status, 0) == child && status == 0);
}

int main(int count, char **arguments)
{
    (void)arguments;
    if (count > 1) {
        const int status = programs_play();
        fflush(stdout);
        return status;
    }
    static const char *const mount[] = {"/sbin/mount_tmpfs", "/private/var/run", NULL};
    struct file first, last;
    setvbuf(stdout, NULL, _IOLBF, 0);
    run(mount);
    CHECK(mkdir(DIRECTORY, 0700) == 0 && chown(DIRECTORY, SERVER_USER, SERVER_USER) == 0);
    // The one that started before that place was there had nowhere to keep its epoch.
    pid_t server = server_wait(0);
    CHECK(kill(server, SIGKILL) == 0);
    server = server_wait(server);
    for (int i = 0; i < 2000 && !file_read(&first); i++)
        usleep(5000);
    CHECK(file_read(&first) && first.words[2] == 1);

    int out[2], in[2];
    const int spare[2] = {open("/dev/null", O_RDONLY), open("/dev/null", O_RDONLY)}; // 3 and 4
    CHECK(pipe(out) == 0 && pipe(in) == 0);
    close(spare[0]);
    close(spare[1]);
    // A program of its own, as launchd's port is not a child's before it has one.
    extern char **environ;
    char *const programs_arguments[] = {"/bin/windows", "programs", NULL};
    posix_spawn_file_actions_t files;
    pid_t programs = 0;
    CHECK(out[1] > FROM_ROOT && in[0] > FROM_ROOT);
    CHECK(posix_spawn_file_actions_init(&files) == 0 &&
          posix_spawn_file_actions_adddup2(&files, out[1], TO_ROOT) == 0 &&
          posix_spawn_file_actions_adddup2(&files, in[0], FROM_ROOT) == 0);
    for (int i = 0; i < 2; i++) {
        CHECK(posix_spawn_file_actions_addclose(&files, out[i]) == 0);
        CHECK(posix_spawn_file_actions_addclose(&files, in[i]) == 0);
    }
    CHECK(posix_spawn(&programs, programs_arguments[0], &files, NULL, programs_arguments,
                      environ) == 0);
    posix_spawn_file_actions_destroy(&files);
    close(out[1]);
    close(in[0]);
    uint32_t kills = 0;
    char word;
    while (read(out[0], &word, 1) == 1) {
        if (word == 'c') { // as login does
            CHECK(chown("/dev/console", USER, (gid_t)-1) == 0);
            CHECK(write(in[1], "c", 1) == 1);
            continue;
        }
        server = server_wait(0);
        CHECK(server > 0 && kill(server, SIGKILL) == 0);
        kills++;
        CHECK(write(in[1], "k", 1) == 1);
    }
    int status = -1;
    CHECK(waitpid(programs, &status, 0) == programs && status == 0);
    // Each server took an epoch of its own, some perhaps died before that, and the key is the same.
    CHECK(file_read(&last) && memcmp(last.key, first.key, sizeof last.key) == 0);
    CHECK(last.words[2] >= 18 && last.words[2] <= 1 + kills);
    printf("display: %u servers were killed, and the last has epoch %u\n", kills, last.words[2]);
    printf("display: %lu checks, %lu failed\n", checks, failures);
    printf("display: done\n");
    fflush(stdout);
    for (;;)
        pause();
}
