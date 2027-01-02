/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Tests/boot/display/look.c against a machine played by this program: a serial log,
 * and a monitor that answers each screendump with picture 1. The machine has a megabyte of
 * memory with the kernel's messages in it, which look saves when something is wrong.
 *
 *   check <look> <folder>
 */

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../../images/display/pattern.h"

enum { WIDTH = 64, HEIGHT = 48, KERNEL_LINES = 2000, PICTURE_SECONDS = 2 };

static _Noreturn void stop(const char *what)
{
    perror(what);
    exit(2);
}

static void draw(const char *path, uint32_t picture)
{
    FILE *file = fopen(path, "wb");

    if (!file)
        stop(path);
    fprintf(file, "P6\n%d %d\n255\n", WIDTH, HEIGHT);
    for (uint32_t y = 0; y < HEIGHT; y++) {
        for (uint32_t x = 0; x < WIDTH; x++) {
            const uint32_t color = pattern_pixel(picture, x, y);

            fputc((int)(color >> 16 & 0xff), file);
            fputc((int)(color >> 8 & 0xff), file);
            fputc((int)(color & 0xff), file);
        }
    }
    if (fclose(file) != 0)
        stop(path);
}

/* What the machine says about itself when it is asked. */
enum machine { TELLS, REFUSES, DIES };

enum { MEMORY = 1 << 20, BUFFER_AT = 0x4560, TEXT_SIZE = 32, TEXT_NEXT = 12 };

#define TEXT_ADDRESS 0xffffff8012345000ull

/* The argument of that name. */
static long long argument(const char *line, const char *name)
{
    const char *at = strstr(line, name);

    return at ? strtoll(at + strlen(name) + 2, NULL, 10) : -1;
}

/* struct msgbuf of the kernel and its ring, of which the end comes before the start. */
static void write_memory(const char *line)
{
    static const char ring[TEXT_SIZE + 1] = "and stopped\nthe kernel started \n";
    static const uint32_t head[4] = {0x063061, TEXT_SIZE, TEXT_NEXT, 0};
    static const uint64_t text = TEXT_ADDRESS;
    const size_t size = (size_t)argument(line, "size");
    uint8_t *memory = calloc(1, MEMORY);
    char path[1200];
    const char *name = strstr(line, "\"filename\":\"");
    FILE *file;

    if (!memory || !name || sscanf(name, "\"filename\":\"%1199[^\"]", path) != 1 || size > MEMORY)
        stop("memory");
    file = fopen(path, "wb");
    if (strstr(line, "pmemsave")) {
        /* What looks like one and has no address of the kernel is none. */
        memcpy(memory + 64, head, sizeof(head));
        memcpy(memory + BUFFER_AT, head, sizeof(head));
        memcpy(memory + BUFFER_AT + sizeof(head), &text, sizeof(text));
    }
    else {
        memcpy(memory, ring, TEXT_SIZE);
    }
    if (!file || fwrite(memory, 1, size, file) != size || fclose(file) != 0)
        stop(path);
    free(memory);
}

/* The answer, or NULL when it refuses. */
static const char *tell(const char *line)
{
    if (strstr(line, "info registers"))
        return "{\"return\": \"CPU#0\\r\\nPC=1 \\\"x\\\"\\r\\n\"}\n";
    if (strstr(line, "query-target"))
        return "{\"return\": {\"arch\": \"x86_64\"}}\n";
    if (strstr(line, "query-memory"))
        return "{\"return\": {\"base-memory\": 1048576, \"plugged-memory\": 0}}\n";
    if (strstr(line, "pmemsave") && argument(line, "val") == 0) {
        write_memory(line);
        return "{\"return\": {}}\n";
    }
    /* The first processor runs a program. */
    if (strstr(line, "memsave") && argument(line, "val") == (long long)TEXT_ADDRESS &&
        argument(line, "cpu-index") == 1) {
        write_memory(line);
        return "{\"return\": {}}\n";
    }
    return NULL;
}

/* Until look asks the machine to end. */
static _Noreturn void monitor(int listener, const char *shot, uint32_t picture, enum machine kind)
{
    static const char done[] = "{\"return\": {}}\n";
    static const char refused[] = "{\"error\": {\"desc\": \"no\"}}\n";
    const int connection = accept(listener, NULL, NULL);
    FILE *in = connection < 0 ? NULL : fdopen(connection, "r");
    char line[2048];

    while (in && fgets(line, sizeof(line), in)) {
        const char *text = done;

        if (strstr(line, "screendump")) {
            draw(shot, picture);
        }
        else if (!strstr(line, "quit") && !strstr(line, "qmp_capabilities")) {
            if (kind == DIES)
                break;
            text = kind == TELLS ? tell(line) : NULL;
            if (!text)
                text = refused;
        }
        if (write(connection, text, strlen(text)) < 0 || strstr(line, "quit"))
            break;
    }
    _exit(0);
}

/* A program that starts right after the kernel has said a lot, and shows its picture for
 * some seconds. Look's exit status; what it says is in <run>/said.txt. */
static int boot(const char *look, const char *folder, int run, uint32_t picture, unsigned seconds,
                enum machine kind)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    char log_path[512], shot[512], said[512];
    const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    pid_t machine, looker;
    int status = 0;
    FILE *log;

    snprintf(log_path, sizeof(log_path), "%s/%d", folder, run);
    if (mkdir(log_path, 0700) != 0)
        stop(log_path);
    snprintf(log_path, sizeof(log_path), "%s/%d/serial.log", folder, run);
    snprintf(said, sizeof(said), "%s/%d/said.txt", folder, run);
    snprintf(shot, sizeof(shot), "%s/%d/shot.ppm", folder, run);
    if ((size_t)snprintf(address.sun_path, sizeof(address.sun_path), "%s/%d/qmp", folder, run) >=
        sizeof(address.sun_path))
        stop("the name of the socket is too long");
    log = fopen(log_path, "w");
    if (!log || listener < 0 || bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(listener, 1) != 0)
        stop(folder);
    /* One write, so that look cannot see the picture's line without the next. */
    setvbuf(log, NULL, _IOFBF, KERNEL_LINES * 64);
    fflush(stdout);
    machine = fork();
    if (machine == 0)
        monitor(listener, shot, picture, kind);
    close(listener);
    looker = fork();
    if (looker == 0) {
        if (!freopen(said, "w", stdout) || dup2(1, 2) != 2)
            _exit(127);
        execl(look, look, "pictures", address.sun_path, log_path, shot, "60", (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < KERNEL_LINES; i++)
        fprintf(log, "the kernel's line %d\r\n", i);
    fprintf(log, "display: look 1 %d %d\r\n", WIDTH, HEIGHT);
    if (seconds != 0) {
        fflush(log);
        sleep(seconds);
    }
    fprintf(log, "display: next\r\ndisplay: 1 checks, 0 failed\r\ndisplay: done\r\n");
    fclose(log);
    waitpid(looker, &status, 0);
    kill(machine, SIGKILL);
    waitpid(machine, NULL, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Is the text in the file, and before the other one? */
static bool has(const char *folder, int run, const char *name, const char *what, const char *later)
{
    char path[512], text[4096];
    const char *at, *then;
    size_t length;
    FILE *file;

    snprintf(path, sizeof(path), "%s/%d/%s", folder, run, name);
    file = fopen(path, "r");
    if (!file)
        return false;
    length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[length] = 0;
    at = strstr(text, what);
    then = later ? strstr(text, later) : at;
    return at && then && at <= then;
}

static bool is_there(const char *folder, int run, const char *name)
{
    return has(folder, run, name, "", NULL);
}

static int checks, failed;

static void check(bool right, const char *what)
{
    checks++;
    if (!right) {
        printf("FAIL: %s\n", what);
        failed++;
    }
}

int main(int argc, char **argv)
{
    static const char *const said = "said.txt", *const messages = "serial-messages.txt",
                             *const registers = "serial-registers.txt";
    const char *look = argv[1], *folder = argv[2];

    if (argc != 3)
        return 2;
    check(boot(look, folder, 1, 1, PICTURE_SECONDS, TELLS) == 0 &&
              has(folder, 1, said, ": seen", NULL),
          "the picture is not seen after many lines of the kernel");
    check(!is_there(folder, 1, messages) && !is_there(folder, 1, registers),
          "the state of a machine that did well is saved");

    check(boot(look, folder, 2, 2, PICTURE_SECONDS, TELLS) == 1, "another picture passes for it");
    check(has(folder, 2, said, "NOT SEEN", "saved in"), "the first error does not come first");
    check(has(folder, 2, messages, "the kernel started \nand stopped\n", NULL),
          "the kernel's messages are not saved in their order");
    check(has(folder, 2, registers, "CPU#0\nPC=1 \"x\"\n", "half a second later\nCPU#0"),
          "the registers are not saved twice");
    check(!is_there(folder, 2, "shot.ppm.memory"), "the machine's memory is left behind");

    /* The picture is gone before anybody can look: that is not a screen of 0 x 0. */
    check(boot(look, folder, 3, 3, 0, REFUSES) == 1 &&
              has(folder, 3, said, "NOT LOOKED AT", NULL) && !has(folder, 3, said, "0 x 0", NULL),
          "it does not say that it came too late");
    check(!is_there(folder, 3, messages), "a machine that says nothing has messages");

    check(boot(look, folder, 4, 2, PICTURE_SECONDS, DIES) == 1 &&
              has(folder, 4, said, "NOT SEEN", "the machine ended"),
          "a machine that ends while it is asked hides the error");
    printf("display_look: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
