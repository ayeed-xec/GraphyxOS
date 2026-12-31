// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Holds one processor of a QEMU machine, so that it is there and never runs:
//
//   gdb-hold SOCKET THREAD
//
// The machine was started stopped (-S) with its debugger port on the Unix socket
// SOCKET. This speaks GDB's remote protocol (GDB manual, appendix E): it lets every
// thread go but THREAD, which counts from 1, and stays connected, because QEMU lets
// all of them go when the debugger leaves. It ends with the machine.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int port;

static void die(const char *what)
{
    fprintf(stderr, "gdb-hold: %s\n", what);
    exit(1);
}

static char next(void)
{
    char c;
    if (read(port, &c, 1) != 1)
        die("the machine closed the port");
    return c;
}

static void put(const char *packet)
{
    char buffer[2048];
    unsigned char sum = 0;
    for (const char *p = packet; *p != '\0'; p++)
        sum = (unsigned char)(sum + (unsigned char)*p);
    int n = snprintf(buffer, sizeof(buffer), "$%s#%02x", packet, sum);
    if (n < 0 || (size_t)n >= sizeof(buffer) || write(port, buffer, (size_t)n) != n)
        die("the port does not take a packet");
    if (next() != '+')
        die("a packet was not acknowledged");
}

static void ask(const char *packet, char *answer, size_t size)
{
    size_t n = 0;
    put(packet);
    while (next() != '$') {
    }
    for (char c = next(); c != '#'; c = next())
        if (n + 1 < size)
            answer[n++] = c;
    answer[n] = '\0';
    next();
    next();
    if (write(port, "+", 1) != 1)
        die("the port does not take an answer");
}

int main(int argc, char **argv)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    char answer[4096], go[1024] = "vCont";
    int held = argc == 3 ? atoi(argv[2]) : 0, found = 0;

    if (held < 1 || strlen(argv[1]) >= sizeof(address.sun_path)) {
        fprintf(stderr, "usage: gdb-hold SOCKET THREAD\n");
        return 2;
    }
    strcpy(address.sun_path, argv[1]);
    port = socket(AF_UNIX, SOCK_STREAM, 0);
    if (port < 0 || connect(port, (struct sockaddr *)&address, sizeof(address)) != 0)
        die("cannot connect");

    // "m1,2,3" and then "l": the threads, in hexadecimal.
    for (ask("qfThreadInfo", answer, sizeof(answer)); answer[0] == 'm';
         ask("qsThreadInfo", answer, sizeof(answer)))
        for (char *id = strtok(answer + 1, ","); id != NULL; id = strtok(NULL, ",")) {
            if (strtol(id, NULL, 16) == held) {
                found = 1;
                continue;
            }
            size_t n = strlen(go);
            if ((size_t)snprintf(go + n, sizeof(go) - n, ";c:%s", id) >= sizeof(go) - n)
                die("too many threads");
        }
    if (!found)
        die("there is no such thread");
    put(go);
    printf("gdb-hold: thread %d is held\n", held);
    fflush(stdout);
    while (read(port, answer, sizeof(answer)) > 0) {
    }
    return 0;
}
