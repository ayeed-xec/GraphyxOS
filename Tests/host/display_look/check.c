/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Tests/boot/display/look.c against a machine played by this program: a serial log,
 * and a monitor that answers each screendump with picture 1.
 *
 *   check <look> <folder>
 */

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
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

/* Until look asks the machine to end. */
static _Noreturn void monitor(int listener, const char *shot, uint32_t picture)
{
    static const char done[] = "{\"return\": {}}\n";
    const int connection = accept(listener, NULL, NULL);
    FILE *in = connection < 0 ? NULL : fdopen(connection, "r");
    char line[2048];

    while (in && fgets(line, sizeof(line), in)) {
        if (strstr(line, "screendump"))
            draw(shot, picture);
        if (write(connection, done, sizeof(done) - 1) < 0 || strstr(line, "quit"))
            break;
    }
    _exit(0);
}

/* A program that starts right after the kernel has said a lot, and shows its picture for
 * some seconds. Look's exit status; what it says is in <picture>.txt. */
static int boot(const char *look, const char *folder, uint32_t picture, unsigned seconds)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    char log_path[512], shot[512], said[512];
    const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    pid_t machine, looker;
    int status = 0;
    FILE *log;

    snprintf(log_path, sizeof(log_path), "%s/%u.log", folder, picture);
    snprintf(said, sizeof(said), "%s/%u.txt", folder, picture);
    snprintf(shot, sizeof(shot), "%s/%u.ppm", folder, picture);
    if ((size_t)snprintf(address.sun_path, sizeof(address.sun_path), "%s/%u", folder, picture) >=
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
        monitor(listener, shot, picture);
    close(listener);
    looker = fork();
    if (looker == 0) {
        if (!freopen(said, "w", stdout))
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

static bool said(const char *folder, uint32_t picture, const char *what)
{
    char path[512], text[4096];
    size_t length;
    FILE *file;

    snprintf(path, sizeof(path), "%s/%u.txt", folder, picture);
    file = fopen(path, "r");
    if (!file)
        stop(path);
    length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[length] = 0;
    printf("%s", text);
    return strstr(text, what) != NULL;
}

int main(int argc, char **argv)
{
    int failed = 0;

    if (argc != 3)
        return 2;
    if (boot(argv[1], argv[2], 1, PICTURE_SECONDS) != 0 || !said(argv[2], 1, ": seen")) {
        printf("FAIL: the picture is not seen after %d lines of the kernel\n", KERNEL_LINES);
        failed++;
    }
    if (boot(argv[1], argv[2], 2, PICTURE_SECONDS) != 1 || !said(argv[2], 2, "NOT SEEN")) {
        printf("FAIL: another picture passes for it\n");
        failed++;
    }
    /* The picture is gone before anybody can look: that is not a screen of 0 x 0. */
    if (boot(argv[1], argv[2], 3, 0) != 1 || !said(argv[2], 3, "NOT LOOKED AT") ||
        said(argv[2], 3, "0 x 0")) {
        printf("FAIL: it does not say that it came too late\n");
        failed++;
    }
    printf("display_look: 3 checks, %d failed\n", failed);
    return failed != 0;
}
