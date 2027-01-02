/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Looks at the screen of a QEMU machine and says whether it is what it must be:
 *
 *   look pictures <QMP socket> <serial log> <screenshot> <seconds>
 *       follows the lines of Tests/images/display/display.c in the log. While a line
 *       "display: look" or "either" holds, a screendump must have that picture, byte
 *       by byte. Ends well at "display: done" when all were seen and nothing failed.
 *
 *   look text <QMP socket> <serial log> <screenshot> <seconds> <text>...
 *       waits until the screen has all of the texts, in the kernel's own font.
 *
 *   look panic <QMP socket> <serial log> <screenshot> <seconds> <text>...
 *       waits for picture 1 of display.c first, and then for the texts instead of it.
 *
 * In each case it ends the machine. The screenshot is written again for every look; the last one
 * stays. That of a picture that was never seen stays beside it, with ".wrong.ppm" after its name.
 */

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "../../images/display/pattern.h"
#include "iso_font.c"

#define FONT_WIDTH 8
#define FONT_HEIGHT 16

static const char *socket_path, *log_path, *shot_path;
static int monitor = -1;
static double deadline;

static double seconds(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static void rest(long ms)
{
    const struct timespec time = {ms / 1000, ms % 1000 * 1000000};

    nanosleep(&time, NULL);
}

/* QEMU drops what it has not read when the socket closes, so wait until it does. */
static void end_machine(void)
{
    static const char quit[] = "{\"execute\":\"quit\"}\n";

    char byte;

    if (monitor < 0 || write(monitor, quit, sizeof(quit) - 1) != (ssize_t)sizeof(quit) - 1)
        return;
    while (read(monitor, &byte, 1) > 0)
        continue;
}

static _Noreturn void fail(const char *what)
{
    fprintf(stderr, "look: %s\n", what);
    exit(1);
}

/* QMP: a line of JSON each way, and events in between. */

static bool reply(void)
{
    static char line[65536];
    size_t length = 0;

    for (;;) {
        char c;
        const ssize_t got = read(monitor, &c, 1);

        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            fail("the machine ended");
        if (c != '\n') {
            if (length < sizeof(line) - 1)
                line[length++] = c;
            continue;
        }
        line[length] = 0;
        length = 0;
        if (strstr(line, "\"return\""))
            return true;
        if (strstr(line, "\"error\""))
            return false;
    }
}

static bool ask(const char *command)
{
    const size_t length = strlen(command);

    if (write(monitor, command, length) != (ssize_t)length)
        fail("the machine ended");
    return reply();
}

static void open_monitor(void)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};

    if (strlen(socket_path) >= sizeof(address.sun_path))
        fail("the name of the socket is too long");
    memcpy(address.sun_path, socket_path, strlen(socket_path) + 1);
    for (; seconds() < deadline; rest(100)) {
        monitor = socket(AF_UNIX, SOCK_STREAM, 0);
        if (monitor >= 0 && connect(monitor, (struct sockaddr *)&address, sizeof(address)) == 0) {
            if (!ask("{\"execute\":\"qmp_capabilities\"}\n"))
                fail("QMP refuses");
            return;
        }
        close(monitor);
    }
    fail("no machine");
}

/* The screen, as 0x00RRGGBB. */
struct screen {
    uint32_t width, height;
    uint8_t *rgb;
};

static bool take(struct screen *screen)
{
    char command[1200];
    unsigned width, height, most;
    size_t size;
    FILE *file;

    snprintf(command, sizeof(command),
             "{\"execute\":\"screendump\",\"arguments\":{\"filename\":\"%s\"}}\n", shot_path);
    if (!ask(command))
        return false;
    file = fopen(shot_path, "rb");
    if (!file)
        return false;
    if (fscanf(file, "P6 %u %u %u", &width, &height, &most) != 3 || fgetc(file) == EOF ||
        most != 255 || width == 0 || height == 0 || width > 16384 || height > 16384)
        fail("the screenshot is no picture");
    size = (size_t)width * height * 3;
    screen->rgb = realloc(screen->rgb, size);
    if (!screen->rgb || fread(screen->rgb, 1, size, file) != size)
        fail("the screenshot is too short");
    fclose(file);
    screen->width = width;
    screen->height = height;
    return true;
}

static uint32_t pixel(const struct screen *screen, uint32_t x, uint32_t y)
{
    const uint8_t *p = screen->rgb + ((size_t)y * screen->width + x) * 3;

    return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

struct look {
    unsigned picture, width, height;
    unsigned other, x, y, across, down; /* a part with another picture */
};

/* The smallest rectangle around the wrong pixels: [left, right) and [top, bottom). */
struct box {
    uint32_t left, top, right, bottom;
};

/* How many pixels are wrong, and where. */
static size_t differences(const struct screen *screen, const struct look *look, struct box *box)
{
    size_t wrong = 0;

    *box = (struct box){look->width, look->height, 0, 0};

    if (screen->width != look->width || screen->height != look->height)
        return SIZE_MAX;
    for (uint32_t y = 0; y < look->height; y++) {
        for (uint32_t x = 0; x < look->width; x++) {
            const bool part = x >= look->x && x - look->x < look->across && y >= look->y &&
                              y - look->y < look->down;

            if (pixel(screen, x, y) == pattern_pixel(part ? look->other : look->picture, x, y))
                continue;
            wrong++;
            box->left = x < box->left ? x : box->left;
            box->right = x >= box->right ? x + 1 : box->right;
            box->top = y < box->top ? y : box->top;
            box->bottom = y + 1;
        }
    }
    return wrong;
}

/* The next whole line of the log, or NULL while there is none. */
static char *next_line(void)
{
    static FILE *log;
    static char line[4096];
    static size_t length;
    int c;

    if (!log && !(log = fopen(log_path, "rb")))
        return NULL;
    clearerr(log);
    while ((c = fgetc(log)) != EOF) {
        if (c == '\n') {
            line[length] = 0;
            length = 0;
            return line;
        }
        if (c != 0 && c != '\r' && length < sizeof(line) - 1)
            line[length++] = (char)c;
    }
    return NULL;
}

/* A line of the program, after what the kernel may have put before it. */
static const char *program_line(void)
{
    const char *line, *ours;

    while ((line = next_line())) {
        if (strstr(line, "panic(cpu "))
            fail(line);
        if ((ours = strstr(line, "display: ")))
            return ours;
    }
    return NULL;
}

/* The last screen, for who looks for the reason. */
static void keep_wrong(void)
{
    char kept[1100];

    if (snprintf(kept, sizeof(kept), "%s.wrong.ppm", shot_path) >= (int)sizeof(kept) ||
        rename(shot_path, kept) != 0)
        fprintf(stderr, "look: the wrong screen could not be kept\n");
    else
        printf("look: that screen is %s\n", kept);
}

/* Until the program goes on. The screen may be a moment late, but not for long. */
static bool look_until_next(const struct look *looks, unsigned count, struct screen *screen)
{
    size_t wrong = SIZE_MAX, nearest = SIZE_MAX;
    unsigned seen[2] = {0, 0}, dumps = 0, bad = 0;
    struct box box = {0}, last = {0};
    bool right;

    for (;;) {
        const char *line = next_line();

        if (line) {
            if (strstr(line, "panic(cpu "))
                fail(line);
            if (strstr(line, "display: next"))
                break;
            continue;
        }
        if (seconds() > deadline)
            fail("the program stands still");
        if (count == 1 && seen[0] != 0) {
            rest(20);
            continue;
        }
        if (!take(screen))
            continue;
        dumps++;
        right = false;
        for (unsigned i = 0; i < count && !right; i++) {
            wrong = differences(screen, &looks[i], &box);
            last = i == 0 ? box : last;
            nearest = wrong < nearest ? wrong : nearest;
            if (wrong == 0) {
                seen[i]++;
                right = true;
            }
        }
        bad += !right;
    }
    if (dumps == 0) {
        printf("look: picture %u: NOT LOOKED AT, the program went on before the host took a "
               "screenshot\n",
               looks[0].picture);
        return false;
    }
    if (count == 1) {
        printf("look: picture %u, %u x %u: %s\n", looks[0].picture, looks[0].width, looks[0].height,
               seen[0] ? "seen" : "NOT SEEN");
        if (!seen[0] && nearest == SIZE_MAX)
            printf("look: the screen is %u x %u\n", screen->width, screen->height);
        else if (!seen[0])
            printf("look: at best %zu pixels were wrong, in %u looks; at last those within "
                   "%u x %u at %u, %u\n",
                   nearest, dumps, last.right - last.left, last.bottom - last.top, last.left,
                   last.top);
        if (!seen[0] && dumps > 0)
            keep_wrong();
        return seen[0] != 0;
    }
    /* A mixture is what a screen that tears shows. */
    printf("look: pictures %u and %u in turn: %u and %u times, %u times something else\n",
           looks[0].picture, looks[1].picture, seen[0], seen[1], bad);
    return seen[0] != 0 && seen[1] != 0 && bad == 0;
}

static int pictures(void)
{
    struct screen screen = {0};
    unsigned looked = 0, failed = 0;

    while (seconds() < deadline) {
        struct look looks[2] = {{0}, {0}};
        const char *line = program_line();

        if (!line) {
            rest(20);
            continue;
        }
        if (sscanf(line, "display: look %u %u %u %u %u %u %u %u", &looks[0].picture,
                   &looks[0].width, &looks[0].height, &looks[0].other, &looks[0].x, &looks[0].y,
                   &looks[0].across, &looks[0].down) >= 3) {
            looked++;
            failed += !look_until_next(looks, 1, &screen);
        }
        else if (sscanf(line, "display: either %u %u %u %u", &looks[0].picture, &looks[1].picture,
                        &looks[0].width, &looks[0].height) == 4) {
            looks[1].width = looks[0].width;
            looks[1].height = looks[0].height;
            looked++;
            failed += !look_until_next(looks, 2, &screen);
        }
        else if (strstr(line, " checks, ")) {
            printf("%s\n", line);
            failed += strstr(line, ", 0 failed") == NULL;
        }
        else if (strstr(line, "display: done")) {
            printf("look: %u pictures, %u problems\n", looked, failed);
            return looked == 0 || failed != 0;
        }
        else {
            printf("%s\n", line);
        }
    }
    fail("the program did not end in time");
}

/* Text: white on black or the other way round, in cells of the kernel's font. */

static char character(const struct screen *screen, uint32_t column, uint32_t row)
{
    const uint32_t x = column * FONT_WIDTH, y = row * FONT_HEIGHT;

    for (int c = ' '; c < 127; c++) {
        bool same = true;
        uint32_t on = 0, off = 0;
        bool have_on = false, have_off = false;

        for (uint32_t i = 0; i < FONT_WIDTH * FONT_HEIGHT && same; i++) {
            const uint32_t at = pixel(screen, x + i % FONT_WIDTH, y + i / FONT_WIDTH);
            const bool set =
                iso_font[c * FONT_HEIGHT + (int)(i / FONT_WIDTH)] >> i % FONT_WIDTH & 1;
            uint32_t *color = set ? &on : &off;
            bool *have = set ? &have_on : &have_off;

            same = !*have || *color == at;
            *color = at;
            *have = true;
        }
        if (same && (!have_on || !have_off || on != off))
            return (char)c;
    }
    return '?';
}

/* All rows after each other without a break, since long lines go on in the next. */
static char *read_text(const struct screen *screen)
{
    const uint32_t columns = screen->width / FONT_WIDTH, rows = screen->height / FONT_HEIGHT;
    char *text = malloc((size_t)columns * rows + 1);

    if (!text)
        fail("no memory");
    for (uint32_t row = 0; row < rows; row++) {
        for (uint32_t column = 0; column < columns; column++)
            text[row * columns + column] = character(screen, column, row);
    }
    text[(size_t)columns * rows] = 0;
    return text;
}

static void print_text(const struct screen *screen, const char *text)
{
    const size_t columns = screen->width / FONT_WIDTH;

    for (size_t at = 0; at < strlen(text); at += columns)
        fprintf(stderr, "| %.*s\n", (int)columns, text + at);
}

static bool panicked(void)
{
    const char *line;

    while ((line = next_line())) {
        if (strstr(line, "panic(cpu "))
            return true;
    }
    return false;
}

static int texts(char **wanted, int count, bool after_picture)
{
    struct screen screen = {0}, newer = {0};
    char *text = NULL;
    size_t nearest = SIZE_MAX;
    bool drawn = !after_picture;

    /* After a panic no program draws any more, and the screen of before says why. */
    for (; seconds() < deadline && !drawn; rest(100)) {
        const bool taken = take(&newer);

        if (panicked())
            break;
        if (taken) {
            const struct look first = {.picture = 1, .width = newer.width, .height = newer.height};
            struct box box;
            const size_t wrong = differences(&newer, &first, &box);
            const struct screen older = screen;

            screen = newer;
            newer = older;
            nearest = wrong < nearest ? wrong : nearest;
            drawn = wrong == 0;
        }
    }
    if (!drawn) {
        /* What is there instead tells a machine that stands still from a wrong picture. */
        if (screen.rgb) {
            fprintf(stderr, "look: at best %zu of %u x %u pixels were wrong; the last screen was\n",
                    nearest, screen.width, screen.height);
            print_text(&screen, read_text(&screen));
        }
        fail("no program had its picture on the screen");
    }
    for (; seconds() < deadline; rest(500)) {
        int found = 0;

        if (!take(&screen))
            continue;
        free(text);
        text = read_text(&screen);
        for (int i = 0; i < count; i++)
            found += strstr(text, wanted[i]) != NULL;
        if (found == count) {
            printf("look: the screen, %u x %u, has the text\n", screen.width, screen.height);
            return 0;
        }
    }
    for (int i = 0; i < count; i++) {
        if (!text || !strstr(text, wanted[i]))
            fprintf(stderr, "look: not on the screen: %s\n", wanted[i]);
    }
    if (text)
        print_text(&screen, text);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 6)
        fail("usage: look pictures|text|panic SOCKET LOG SCREENSHOT SECONDS [TEXT...]");
    socket_path = argv[2];
    log_path = argv[3];
    shot_path = argv[4];
    deadline = seconds() + atof(argv[5]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    /* A machine that is gone is an answer, not the end of this program. */
    signal(SIGPIPE, SIG_IGN);
    atexit(end_machine);
    open_monitor();
    if (strcmp(argv[1], "pictures") == 0)
        return pictures();
    if (strcmp(argv[1], "text") == 0 && argc > 6)
        return texts(argv + 6, argc - 6, false);
    if (strcmp(argv[1], "panic") == 0 && argc > 6)
        return texts(argv + 6, argc - 6, true);
    fail("pictures, text or panic");
}
