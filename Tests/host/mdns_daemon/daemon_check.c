/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The whole mDNSResponder as a process of its own, asked through Apple's client library
 * (dnssd_clientstub.c), with a DNS server in this program that is good, silent, late or
 * hostile, by the name that is asked for. It runs in a new folder of its own, where
 * ./mDNSResponder is the program, and as nobody when it is started by root.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "dns.h"
#include "dns_sd.h"

enum { NOBODY = 65534, PATIENCE = 15000, ANY = 0, LOOPBACK = 1 };

static pid_t daemon_process;
static struct message reply;

static int64_t now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void fail(const char *what)
{
    perror(what);
    if (daemon_process > 0)
        kill(daemon_process, SIGKILL);
    exit(1);
}

/* ---- the DNS server: two of them, and a stranger ---- */

enum { FIRST, SECOND, STRANGER, SERVERS };

static struct server {
    int packets, listener, connection;
    uint16_t port;
} servers[SERVERS];

/* How often a server was asked for a name. */
static struct {
    int server;
    char name[256];
    uint16_t type;
} asked[4096];
static size_t asked_count;

static size_t times(int server, const char *name, uint16_t type)
{
    size_t count = 0;

    for (size_t i = 0; i < asked_count; i++)
        count += asked[i].server == server && asked[i].type == type &&
                 strcasecmp(asked[i].name, name) == 0;
    return count;
}

static int open_server(int kind, uint16_t *port)
{
    struct sockaddr_in address = {
        .sin_family = AF_INET, .sin_port = htons(*port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t size = sizeof(address);
    int fd = socket(AF_INET, kind | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);

    if (fd < 0 || bind(fd, (struct sockaddr *)&address, size) != 0 ||
        getsockname(fd, (struct sockaddr *)&address, &size) != 0 ||
        (kind == SOCK_STREAM && listen(fd, 5) != 0))
        fail("a DNS server");
    *port = ntohs(address.sin_port);
    return fd;
}

static bool starts(const char *name, const char *with)
{
    return strncasecmp(name, with, strlen(with)) == 0;
}

/* The answer to a question; false when there is none to give now. */
static bool make_reply(int server, const uint8_t *bytes, const char *name, uint16_t type,
                       bool stream)
{
    const uint8_t last = server == FIRST ? 7 : 8;

    dns_begin(&reply, dns_get16(bytes), RESPONSE);
    dns_question(&reply, name, type);
    if (starts(name, "silent") || (starts(name, "late") && times(server, name, type) < 2))
        return false;
    if (starts(name, "none")) {
        dns_begin(&reply, dns_get16(bytes), RESPONSE | NXDOMAIN);
        dns_question(&reply, name, type);
        dns_soa(&reply, "example.com", 900, 60);
    }
    else if (starts(name, "alias") && type == A) {
        dns_alias(&reply, name, 300, "target.example.com");
        dns_a(&reply, "target.example.com", 300, last);
    }
    else if (starts(name, "long") && type == TXT) {
        if (!stream) {
            dns_begin(&reply, dns_get16(bytes), RESPONSE | TRUNCATED);
            dns_question(&reply, name, type);
            return true;
        }
        for (int i = 0; i < 20; i++) {
            uint8_t text[201] = {200};
            size_t place = dns_record(&reply, ANSWER, name, TXT, IN, 300);

            memset(text + 1, 'a' + i, 200);
            dns_put(&reply, text, sizeof(text));
            dns_end(&reply, place);
        }
    }
    else if (type == A && strchr(name, '.') != NULL)
        dns_a(&reply, name, starts(name, "short") ? 1 : 300, last);
    else
        dns_soa(&reply, "example.com", 900, 60);
    return true;
}

static void serve_packet(int which)
{
    struct sockaddr_in from;
    socklen_t size = sizeof(from);
    uint8_t bytes[2048];
    char name[256];
    uint16_t type;
    ssize_t got =
        recvfrom(servers[which].packets, bytes, sizeof(bytes), 0, (struct sockaddr *)&from, &size);

    if (got < 0 || !dns_asks(bytes, (size_t)got, name, &type))
        return;
    if (asked_count < sizeof(asked) / sizeof(asked[0])) {
        asked[asked_count].server = which;
        asked[asked_count].type = type;
        snprintf(asked[asked_count++].name, sizeof(asked[0].name), "%s", name);
    }
    if (starts(name, "forged")) {
        /* First from someone else, and from the server with another number. */
        dns_begin(&reply, dns_get16(bytes), RESPONSE);
        dns_question(&reply, name, type);
        dns_a(&reply, name, 300, 66);
        sendto(servers[STRANGER].packets, reply.bytes, reply.size, 0, (struct sockaddr *)&from,
               size);
        reply.bytes[1] ^= 1;
        sendto(servers[which].packets, reply.bytes, reply.size, 0, (struct sockaddr *)&from, size);
        usleep(50000);
    }
    if (make_reply(which, bytes, name, type, false))
        sendto(servers[which].packets, reply.bytes, reply.size, 0, (struct sockaddr *)&from, size);
}

static void serve_stream(struct server *server, int which)
{
    uint8_t bytes[2048], size[2];
    char name[256];
    uint16_t type;
    const ssize_t got = recv(server->connection, bytes, sizeof(bytes), 0);

    /* A question this small comes in one piece on the loopback interface. */
    if (got > 2 && dns_asks(bytes + 2, (size_t)got - 2, name, &type) &&
        make_reply(which, bytes + 2, name, type, true)) {
        size[0] = (uint8_t)(reply.size >> 8);
        size[1] = (uint8_t)reply.size;
        CHECK(send(server->connection, size, 2, MSG_NOSIGNAL) == 2);
        CHECK(send(server->connection, reply.bytes, reply.size, MSG_NOSIGNAL) ==
              (ssize_t)reply.size);
    }
    if (got <= 0) {
        close(server->connection);
        server->connection = -1;
    }
}

/* ---- programs ---- */

enum { ASKS = 16 };

/* One request of the client library, and what came of it. */
struct ask {
    DNSServiceRef ref;
    unsigned added, removed;
    DNSServiceErrorType error;
    char text[256]; /* the last address, or name */
    size_t size;    /* of all the data */
};

static struct ask *asks[ASKS];

static void opened(struct ask *ask, DNSServiceErrorType error)
{
    CHECK(error == kDNSServiceErr_NoError);
    if (error != kDNSServiceErr_NoError)
        ask->ref = NULL;
    for (int i = 0; i < ASKS; i++)
        if (asks[i] == NULL) {
            asks[i] = ask;
            return;
        }
    abort();
}

static void close_ask(struct ask *ask)
{
    for (int i = 0; i < ASKS; i++)
        if (asks[i] == ask)
            asks[i] = NULL;
    if (ask->ref != NULL)
        DNSServiceRefDeallocate(ask->ref);
    ask->ref = NULL;
}

/* Serves everyone until <number> is there, or the time is over. */
static bool run_until(const unsigned *number, unsigned wanted, int64_t ms)
{
    const int64_t end = now_ms() + ms;

    while (number == NULL || *number < wanted) {
        struct pollfd look[ASKS + 3 * SERVERS];
        int owner[ASKS + 3 * SERVERS];
        nfds_t count = 0;
        const int64_t left = end - now_ms();

        if (left <= 0)
            return number == NULL;
        for (int i = 0; i < SERVERS; i++) {
            const int fds[] = {servers[i].packets, servers[i].listener, servers[i].connection};

            for (int k = 0; k < 3; k++)
                if (fds[k] >= 0) {
                    look[count] = (struct pollfd){.fd = fds[k], .events = POLLIN};
                    owner[count++] = ASKS + i * 3 + k;
                }
        }
        for (int i = 0; i < ASKS; i++)
            if (asks[i] != NULL && asks[i]->ref != NULL) {
                look[count] =
                    (struct pollfd){.fd = DNSServiceRefSockFD(asks[i]->ref), .events = POLLIN};
                owner[count++] = i;
            }
        if (poll(look, count, (int)left) < 0 && errno != EINTR)
            fail("poll");
        for (nfds_t i = 0; i < count; i++) {
            if (look[i].revents == 0)
                continue;
            if (owner[i] < ASKS) {
                struct ask *ask = asks[owner[i]];
                DNSServiceErrorType error = DNSServiceProcessResult(ask->ref);

                if (error != kDNSServiceErr_NoError) {
                    ask->error = error;
                    DNSServiceRefDeallocate(ask->ref);
                    ask->ref = NULL;
                }
                continue;
            }
            const int which = (owner[i] - ASKS) / 3;
            struct server *server = &servers[which];
            if ((owner[i] - ASKS) % 3 == 0)
                serve_packet(which);
            else if ((owner[i] - ASKS) % 3 == 1)
                server->connection = accept4(server->listener, NULL, NULL, SOCK_CLOEXEC);
            else
                serve_stream(server, which);
        }
    }
    return true;
}

static void DNSSD_API address_told(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                                   DNSServiceErrorType error, const char *name,
                                   const struct sockaddr *address, uint32_t ttl, void *context)
{
    struct ask *ask = context;

    (void)ref, (void)interface, (void)name, (void)ttl;
    if (error != kDNSServiceErr_NoError) {
        ask->error = error;
        return;
    }
    if ((flags & kDNSServiceFlagsAdd) == 0) {
        ask->removed++;
        return;
    }
    ask->added++;
    if (address->sa_family == AF_INET)
        inet_ntop(AF_INET, &((const struct sockaddr_in *)(const void *)address)->sin_addr,
                  ask->text, sizeof(ask->text));
    else
        inet_ntop(AF_INET6, &((const struct sockaddr_in6 *)(const void *)address)->sin6_addr,
                  ask->text, sizeof(ask->text));
}

static void ask_address(struct ask *ask, const char *name, DNSServiceFlags flags)
{
    memset(ask, 0, sizeof(*ask));
    opened(ask, DNSServiceGetAddrInfo(&ask->ref, flags | kDNSServiceFlagsReturnIntermediates, ANY,
                                      kDNSServiceProtocol_IPv4, name, address_told, ask));
}

/* Until the request has an answer or an error. */
static void settle(struct ask *ask)
{
    const int64_t end = now_ms() + PATIENCE;

    while (ask->added == 0 && ask->error == 0 && now_ms() < end)
        run_until(NULL, 0, 20);
}

static bool finds(const char *name, const char *address)
{
    struct ask ask;
    bool good;

    ask_address(&ask, name, 0);
    settle(&ask);
    good = ask.error == 0 && strcmp(ask.text, address) == 0;
    if (!good)
        fprintf(stderr, "%s: \"%s\", error %d\n", name, ask.text, ask.error);
    close_ask(&ask);
    return good;
}

/* ---- the process ---- */

static int listener = -1;
static uint64_t generation;

static void write_file(const char *path, const char *text)
{
    char other[64];
    FILE *file;

    /* In one step, as configd and editors do. */
    snprintf(other, sizeof(other), "%s.new", path);
    file = fopen(other, "w");
    if (file == NULL || fputs(text, file) < 0 || fclose(file) != 0 || rename(other, path) != 0)
        fail(path);
}

static void use_settings(const char *resolvers)
{
    char text[1024];

    snprintf(text, sizeof(text), "%llu\n%s", (unsigned long long)++generation, resolvers);
    write_file("./settings", text);
}

/* One resolver for every name. */
static void use_server(int which, const char *search)
{
    char line[256];

    snprintf(line, sizeof(line), "- 127.0.0.1 %u 2 %s\n", servers[which].port, search);
    use_settings(line);
}

static void start_daemon(void)
{
    daemon_process = fork();
    if (daemon_process < 0)
        fail("fork");
    if (daemon_process > 0)
        return;
    char number[16];
    prctl(PR_SET_PDEATHSIG, SIGKILL); /* it does not stay when this test fails */
    const int log = open("daemon.log", O_WRONLY | O_CREAT | O_APPEND, 0644);

    /* Without the mark that closes it. */
    snprintf(number, sizeof(number), "%d", dup(listener));
    setenv("MDNS_LISTENER", number, 1);
    setenv("MDNS_HOSTS", "./hosts", 1);
    setenv("MDNS_SETTINGS", "./settings", 1);
    setenv("MACHINE_LOG", "1", 1);
    dup2(log, 2);
    execl("./mDNSResponder", "mDNSResponder", NULL);
    _exit(127);
}

/* Ends it with a signal, and tells how it ended. */
static int stop_daemon(int signal)
{
    int status = -1;
    const int64_t end = now_ms() + PATIENCE;

    kill(daemon_process, signal);
    while (waitpid(daemon_process, &status, WNOHANG) == 0) {
        if (now_ms() > end) {
            kill(daemon_process, SIGKILL);
            fprintf(stderr, "the daemon did not end\n");
        }
        run_until(NULL, 0, 20);
    }
    daemon_process = 0;
    return status;
}

static bool log_has(const char *text)
{
    static char log[1 << 22];
    FILE *file = fopen("daemon.log", "r");
    size_t size = file != NULL ? fread(log, 1, sizeof(log) - 1, file) : 0;

    log[size] = 0;
    if (file != NULL)
        fclose(file);
    return strstr(log, text) != NULL;
}

/* ---- names of DNS servers ---- */

static void DNSSD_API record_told(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                                  DNSServiceErrorType error, const char *name, uint16_t type,
                                  uint16_t class, uint16_t size, const void *data, uint32_t ttl,
                                  void *context)
{
    struct ask *ask = context;

    (void)ref, (void)flags, (void)interface, (void)name, (void)type, (void)class, (void)ttl;
    (void)data;
    ask->error = error;
    if (error == kDNSServiceErr_NoError) {
        ask->added++;
        ask->size += size;
    }
}

static void unicast(void)
{
    struct ask ask, second;

    CHECK(finds("ok.example.com", "198.51.100.7"));
    CHECK(times(FIRST, "ok.example.com", A) == 1); /* the second time it knows */
    CHECK(finds("OK.Example.com", "198.51.100.7"));
    CHECK(times(FIRST, "ok.example.com", A) == 1);

    ask_address(&ask, "none.example.com", 0);
    settle(&ask);
    CHECK(ask.error == kDNSServiceErr_NoSuchRecord && ask.added == 0);
    close_ask(&ask);
    CHECK(finds("alias.example.com", "198.51.100.7"));
    CHECK(finds("late.example.com", "198.51.100.7"));
    CHECK(finds("forged.example.com", "198.51.100.7"));

    ask_address(&ask, "silent.example.com", kDNSServiceFlagsTimeout);
    settle(&ask);
    CHECK(ask.error == kDNSServiceErr_Timeout && ask.added == 0);
    close_ask(&ask);

    memset(&ask, 0, sizeof(ask));
    opened(&ask, DNSServiceQueryRecord(&ask.ref, 0, ANY, "long.example.com", kDNSServiceType_TXT,
                                       kDNSServiceClass_IN, record_told, &ask));
    CHECK(run_until(&ask.added, 20, PATIENCE));
    CHECK(ask.size == 20 * 201);
    close_ask(&ask);

    /* Two programs with one question are one on the network. */
    ask_address(&ask, "shared.example.com", 0);
    ask_address(&second, "shared.example.com", 0);
    settle(&ask);
    settle(&second);
    CHECK(strcmp(ask.text, "198.51.100.7") == 0 && strcmp(second.text, "198.51.100.7") == 0);
    CHECK(times(FIRST, "shared.example.com", A) == 1);
    close_ask(&ask);
    close_ask(&second);
}

static void settings(void)
{
    struct ask ask;
    char lines[256];

    /* Another server while a program waits: it is asked, and the old answer goes. */
    ask_address(&ask, "moves.example.com", 0);
    settle(&ask);
    CHECK(strcmp(ask.text, "198.51.100.7") == 0);
    use_server(SECOND, "-");
    CHECK(run_until(&ask.added, 2, PATIENCE));
    CHECK(strcmp(ask.text, "198.51.100.8") == 0);
    close_ask(&ask);

    /* Two servers, each for its names, and a list that completes a single label. */
    snprintf(lines, sizeof(lines),
             "- 127.0.0.1 %u 2 first.test,second.test\n"
             "second.test 127.0.0.1 %u 2 -\n",
             servers[FIRST].port, servers[SECOND].port);
    use_settings(lines);
    run_until(NULL, 0, 300);
    CHECK(finds("a.second.test", "198.51.100.8"));
    CHECK(finds("a.first.test", "198.51.100.7"));
    ask_address(&ask, "none-here", 0);
    settle(&ask);
    CHECK(ask.error == kDNSServiceErr_NoSuchRecord && ask.added == 0);
    close_ask(&ask);
    CHECK(times(FIRST, "none-here.first.test", A) == 1);
    CHECK(times(SECOND, "none-here.second.test", A) == 1);
    CHECK(finds("host", "198.51.100.7"));
    CHECK(times(FIRST, "host.first.test", A) == 1 && times(SECOND, "host.second.test", A) == 0);

    /* No server at all: an error, and not a wait. */
    use_settings("");
    run_until(NULL, 0, 300);
    const int64_t begin = now_ms();
    ask_address(&ask, "nobody.example.com", 0);
    settle(&ask);
    CHECK(ask.error == kDNSServiceErr_NoSuchRecord && now_ms() - begin < 2000);
    /* And the answer as soon as there is one. */
    use_server(FIRST, "-");
    CHECK(run_until(&ask.added, 1, PATIENCE));
    CHECK(strcmp(ask.text, "198.51.100.7") == 0);
    close_ask(&ask);
}

static void hosts(void)
{
    struct ask ask;

    CHECK(finds("file.example.com", "198.51.100.1"));
    CHECK(finds("also.example.com", "198.51.100.1"));
    CHECK(times(FIRST, "file.example.com", A) == 0 && times(FIRST, "also.example.com", A) == 0);
    ask_address(&ask, "changed.example.com", 0);
    settle(&ask);
    CHECK(strcmp(ask.text, "198.51.100.7") == 0);
    write_file("./hosts", "127.0.0.1 localhost\n198.51.100.2 changed.example.com\n");
    CHECK(run_until(&ask.added, 2, PATIENCE));
    CHECK(strcmp(ask.text, "198.51.100.2") == 0);
    close_ask(&ask);
    CHECK(finds("file.example.com", "198.51.100.7"));
    CHECK(finds("localhost", "127.0.0.1"));
}

/* ---- services on this machine ---- */

static void DNSSD_API service_told(DNSServiceRef ref, DNSServiceFlags flags,
                                   DNSServiceErrorType error, const char *name, const char *type,
                                   const char *domain, void *context)
{
    struct ask *ask = context;

    (void)ref, (void)flags, (void)type, (void)domain;
    ask->error = error;
    ask->added++;
    snprintf(ask->text, sizeof(ask->text), "%s", name);
}

static void DNSSD_API browse_told(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                                  DNSServiceErrorType error, const char *name, const char *type,
                                  const char *domain, void *context)
{
    struct ask *ask = context;

    (void)ref, (void)interface, (void)type, (void)domain;
    ask->error = error;
    if ((flags & kDNSServiceFlagsAdd) != 0) {
        ask->added++;
        snprintf(ask->text, sizeof(ask->text), "%s", name);
    }
    else
        ask->removed++;
}

static void DNSSD_API resolve_told(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                                   DNSServiceErrorType error, const char *name, const char *host,
                                   uint16_t port, uint16_t size, const unsigned char *text,
                                   void *context)
{
    struct ask *ask = context;

    (void)ref, (void)flags, (void)interface, (void)name, (void)host;
    ask->error = error;
    ask->added++;
    ask->size = ntohs(port);
    snprintf(ask->text, sizeof(ask->text), "%.*s", size > 0 ? size - 1 : 0, (const char *)text + 1);
}

static void services(void)
{
    struct ask service = {0}, browse = {0}, resolve = {0};
    char type[32], name[64];

    /* Names that no other run of this test on the same link has. */
    snprintf(type, sizeof(type), "_t%d._tcp", (int)getpid() % 1000000);
    snprintf(name, sizeof(name), "Files of %d", (int)getpid());
    opened(&browse, DNSServiceBrowse(&browse.ref, 0, ANY, type, "local", browse_told, &browse));
    opened(&service, DNSServiceRegister(&service.ref, 0, ANY, name, type, "local", NULL,
                                        htons(8080), 4, "\3k=v", service_told, &service));
    CHECK(run_until(&service.added, 1, PATIENCE));
    CHECK(service.error == 0 && strcmp(service.text, name) == 0);
    CHECK(run_until(&browse.added, 1, PATIENCE));
    CHECK(strcmp(browse.text, name) == 0);
    opened(&resolve,
           DNSServiceResolve(&resolve.ref, 0, ANY, name, type, "local", resolve_told, &resolve));
    CHECK(run_until(&resolve.added, 1, PATIENCE));
    CHECK(resolve.size == 8080 && strcmp(resolve.text, "k=v") == 0);
    close_ask(&resolve);
    close_ask(&service);
    CHECK(run_until(&browse.removed, 1, PATIENCE));
    close_ask(&browse);
}

/* ---- limits, signals and the end ---- */

static void limits(void)
{
    enum { MOST = 1024, MORE = 20 };
    static DNSServiceRef refs[MOST + MORE];
    int good = 0;

    for (int i = 0; i < MOST + MORE; i++)
        good += DNSServiceCreateConnection(&refs[i]) == kDNSServiceErr_NoError;
    CHECK(good == MOST);
    for (int i = 0; i < MOST + MORE; i++)
        if (refs[i] != NULL)
            DNSServiceRefDeallocate(refs[i]);
    run_until(NULL, 0, 200);
    CHECK(finds("after.example.com", "198.51.100.7"));
}

static void signals(void)
{
    CHECK(!log_has("ok.example.com")); /* the log is quiet about names */
    kill(daemon_process, SIGUSR1);
    run_until(NULL, 0, 200);
    CHECK(finds("logged.example.com", "198.51.100.7"));
    CHECK(log_has("logged.example.com"));
    kill(daemon_process, SIGUSR1);
    run_until(NULL, 0, 200);
    CHECK(finds("quiet.example.com", "198.51.100.7"));
    CHECK(!log_has("quiet.example.com"));
    kill(daemon_process, SIGHUP); /* SIGINFO in the product */
    run_until(NULL, 0, 500);
    CHECK(log_has("quiet.example.com")); /* the state has the cache */
}

/* It is killed while programs wait: they are told, and the next one works again. */
static void restart(void)
{
    struct ask ask;
    int status;

    ask_address(&ask, "silent-again.example.com", 0);
    run_until(NULL, 0, 100);
    status = stop_daemon(SIGKILL);
    CHECK(WIFSIGNALED(status));
    run_until(NULL, 0, 100);
    CHECK(ask.error == kDNSServiceErr_ServiceNotRunning ||
          ask.error == kDNSServiceErr_DefunctConnection);
    close_ask(&ask);
    /* As launchd does it: the socket is still there, and who connects waits. */
    start_daemon();
    CHECK(finds("again.example.com", "198.51.100.7"));
}

/* ---- speed (ADR-1195) ---- */

/* Above what was measured on 2027-01-02 on a busy machine: 5 and 17. */
enum { MOST_CACHED = 15, MOST_NEW = 40 };

static double now_us(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1e6 + (double)now.tv_nsec / 1e3;
}

/* What the machine itself needs: a new connection to another process, one byte there and
   one back. <end> ends that process. */
static void bare_exchange(bool end)
{
    static struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = "bare"};
    static pid_t other;
    char byte = 1;
    int fd;

    if (other == 0) {
        const int from = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

        if (from < 0 || bind(from, (struct sockaddr *)&address, sizeof(address)) != 0 ||
            listen(from, 100) != 0 || (other = fork()) < 0)
            fail("bare");
        if (other == 0) {
            prctl(PR_SET_PDEATHSIG, SIGKILL);
            for (; (fd = accept(from, NULL, NULL)) >= 0; close(fd))
                if (read(fd, &byte, 1) == 1 && write(fd, &byte, 1) != 1)
                    _exit(1);
            _exit(0);
        }
        close(from);
    }
    if (end) {
        kill(other, SIGKILL);
        waitpid(other, NULL, 0);
        return;
    }
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        write(fd, &byte, 1) != 1 || read(fd, &byte, 1) != 1)
        fail("bare");
    close(fd);
}

/* Microseconds for one, of the best of several rounds: the others say what else ran. */
static double fastest(void (*one)(unsigned number))
{
    enum { ROUNDS = 10, EACH = 100 };
    static unsigned number;
    double best = 1e12;

    for (int round = 0; round < ROUNDS; round++) {
        const double start = now_us();
        double each;

        for (int i = 0; i < EACH; i++)
            one(number++);
        each = (now_us() - start) / EACH;
        if (each < best)
            best = each;
    }
    return best;
}

static void bare(unsigned number)
{
    (void)number;
    bare_exchange(false);
}

static void lookup(const char *name)
{
    struct ask ask;

    ask_address(&ask, name, 0);
    CHECK(run_until(&ask.added, 1, PATIENCE));
    close_ask(&ask);
}

static void cached(unsigned number)
{
    (void)number;
    lookup("known.example.com");
}

static void uncached(unsigned number)
{
    char name[64];

    snprintf(name, sizeof(name), "new%u.example.com", number);
    lookup(name);
}

/* Measured in exchanges of this machine, so that a slow machine has the same limits. */
static void speed(bool optimized)
{
    const double one = fastest(bare), known = fastest(cached), new = fastest(uncached);

    bare_exchange(true);
    printf("daemon: an exchange %.1f us; a cached name %.1f us, %.0f a second, %.1f exchanges; "
           "a new name %.1f us, %.0f a second, %.1f exchanges\n",
           one, known, 1e6 / known, known / one, new, 1e6 / new, new / one);
    if (optimized) {
        CHECK(known < MOST_CACHED * one);
        CHECK(new < MOST_NEW *one);
    }
}

static void prepare(const char *folder)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = "socket"};
    struct rlimit files;

    if (chdir(folder) != 0)
        fail(folder);
    if (geteuid() == 0 && (chown(".", NOBODY, NOBODY) != 0 || setgroups(0, NULL) != 0 ||
                           setgid(NOBODY) != 0 || setuid(NOBODY) != 0))
        fail("nobody");
    getrlimit(RLIMIT_NOFILE, &files);
    files.rlim_cur = files.rlim_max;
    setrlimit(RLIMIT_NOFILE, &files);
    listener = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listener < 0 || bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(listener, 100) != 0)
        fail("socket");
    setenv("DNSSD_UDS_PATH", "socket", 1);
    for (int i = 0; i < SERVERS; i++) {
        servers[i].packets = open_server(SOCK_DGRAM, &servers[i].port);
        servers[i].listener = open_server(SOCK_STREAM, &servers[i].port);
        servers[i].connection = -1;
    }
}

int main(int count, char **words)
{
    int status;

    if (count != 2 && count != 3)
        return 2;
    signal(SIGPIPE, SIG_IGN); /* for which the library sets SO_NOSIGPIPE, where there is one */
    prepare(words[1]);
    write_file("./hosts", "127.0.0.1 localhost\n198.51.100.1 file.example.com also.example.com\n");
    use_server(FIRST, "-");
    start_daemon();
    unicast();
    settings();
    hosts();
    services();
    speed(count == 3);
    limits();
    signals();
    restart();
    status = stop_daemon(SIGTERM);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    return finish("daemon");
}
