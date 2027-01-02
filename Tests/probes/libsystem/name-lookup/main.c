// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R520 to R523, R526, R528 and R529: how a program on macOS finds names. It asks for names
// that are reserved (RFC 2606, RFC 6761) and for names of /etc/hosts as Apple ships it, and
// prints no address but those of the loopback interface, so the results say nothing of the
// network they were made on. Spec: Docs/spec/name-lookup.md.

#include <arpa/inet.h>
#include <dns_sd.h>
#include <netdb.h>
#include <poll.h>
#include <sys/resource.h>
#include <time.h>

#include "../../probe.h"

enum { PATIENCE = 40000, MOST = 3000, TURNS = 200 };

static double now_ms(void)
{
    return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6;
}

// ---- R520: the job ----

static void job(void)
{
    static const char *const wanted[] = {
        "path = ",      "state = ",      "program = ",     "username = ",   "group = ",
        "runs = ",      "spawn type = ", "domain = ",      "properties = ", "socket path = ",
        "path mode = ", "type = ",       "minimum runtime"};
    char line[1024];
    FILE *from = popen("/bin/launchctl print system/com.apple.mDNSResponder 2>&1", "r");

    while (from != NULL && fgets(line, sizeof line, from) != NULL) {
        const char *text = line + strspn(line, " \t");
        for (size_t i = 0; i < sizeof wanted / sizeof wanted[0]; i++)
            if (strncmp(text, wanted[i], strlen(wanted[i])) == 0)
                printf("job line=\"%.*s\"\n", (int)strcspn(text, "\n"), text);
    }
    if (from != NULL)
        printf("job status=%d\n", pclose(from));
}

// ---- R521 and R523: names through getaddrinfo ----

static void look_up(const char *check, const char *name)
{
    const struct addrinfo want = {.ai_socktype = SOCK_STREAM};
    struct addrinfo *list = NULL;
    const double begin = now_ms();
    const int error = getaddrinfo(name, NULL, &want, &list);

    printf("%s name=%s error=%d (%s) ms=%.1f", check, name, error,
           error == 0 ? "none" : gai_strerror(error), now_ms() - begin);
    for (const struct addrinfo *one = list; one != NULL; one = one->ai_next) {
        char text[NI_MAXHOST] = "?";
        getnameinfo(one->ai_addr, one->ai_addrlen, text, sizeof text, NULL, 0, NI_NUMERICHOST);
        const int ours = strncmp(text, "127.", 4) == 0 || strcmp(text, "::1") == 0 ||
                         strncmp(text, "192.0.2.", 8) == 0 || strncmp(text, "2001:db8:", 9) == 0 ||
                         strcmp(text, "255.255.255.255") == 0 || strcmp(text, "fe80::1%lo0") == 0;
        printf(" %s", ours ? text : "(another address)");
    }
    printf("\n");
    if (list != NULL)
        freeaddrinfo(list);
}

// ---- R522: the answers of the client library ----

struct ask {
    unsigned answers, last; // the answers, and whether the last one said that no more come
    int error;
    int quiet;
};

static void DNSSD_API address_told(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                                   DNSServiceErrorType error, const char *name,
                                   const struct sockaddr *address, uint32_t ttl, void *context)
{
    struct ask *ask = context;

    (void)ref;
    ask->answers++;
    ask->error = error;
    ask->last = (flags & kDNSServiceFlagsMoreComing) == 0;
    if (!ask->quiet)
        printf("answer name=%s flags=%#x interface=%s error=%d family=%d ttl=%u\n", name, flags,
               interface == 0             ? "0"
               : interface == 0xffffffffu ? "local-only"
                                          : "other",
               error, address != NULL ? address->sa_family : -1, ttl);
}

// Until an answer says that no more come and nothing more came for a moment.
static double ask_for(const char *name, DNSServiceFlags flags, DNSServiceProtocol protocol,
                      int quiet, struct ask *ask)
{
    DNSServiceRef ref = NULL;
    const double begin = now_ms();
    double at = -1;
    DNSServiceErrorType error;

    *ask = (struct ask){.quiet = quiet};
    error = DNSServiceGetAddrInfo(&ref, flags, 0, protocol, name, address_told, ask);
    if (error != kDNSServiceErr_NoError) {
        printf("answer name=%s refused=%d\n", name, error);
        return -1;
    }
    while (now_ms() - begin < PATIENCE) {
        struct pollfd look = {.fd = DNSServiceRefSockFD(ref), .events = POLLIN};
        if (poll(&look, 1, ask->last ? (quiet ? 0 : 300) : PATIENCE) != 1)
            break;
        if (DNSServiceProcessResult(ref) != kDNSServiceErr_NoError)
            break;
        at = now_ms() - begin;
    }
    DNSServiceRefDeallocate(ref);
    return at;
}

static void answers(void)
{
    static const char *const names[] = {"localhost",       "broadcasthost",
                                        "nothing.invalid", "single-label-that-nobody-has",
                                        "x.localhost",     "nobody-has-this.local"};
    struct ask ask;

    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        for (int with = 0; with < 2; with++) {
            const DNSServiceFlags flags =
                (with ? kDNSServiceFlagsReturnIntermediates : 0) | kDNSServiceFlagsTimeout;
            const double at = ask_for(names[i], flags, 0, 0, &ask);
            printf("answers name=%s intermediates=%d count=%u ms=%.1f\n", names[i], with,
                   ask.answers, at);
        }
    }
}

// ---- R526: how many connections one user gets ----

static void connections(void)
{
    static DNSServiceRef all[MOST];
    struct rlimit files;
    DNSServiceErrorType error = kDNSServiceErr_NoError;
    int count = 0;

    getrlimit(RLIMIT_NOFILE, &files);
    files.rlim_cur = MOST + 100;
    setrlimit(RLIMIT_NOFILE, &files);
    while (count < MOST && (error = DNSServiceCreateConnection(&all[count])) == 0)
        count++;
    printf("connections count=%d error=%d errno=%s\n", count, error,
           error == 0 ? "none" : probe_errno_name(errno));
    for (int i = 0; i < count; i++)
        DNSServiceRefDeallocate(all[i]);
}

// ---- R528: the version, and what an ordinary program may not ----

static void version(void)
{
    uint32_t number = 0, size = sizeof number;
    DNSServiceRef ref = NULL;
    const DNSServiceErrorType error =
        DNSServiceGetProperty(kDNSServiceProperty_DaemonVersion, &number, &size);

    printf("version error=%d size=%u number=%u\n", error, size, number);
    for (int index = 0; index >= -6; index--) {
        struct ask ask = {.quiet = 1};
        const DNSServiceErrorType got = DNSServiceGetAddrInfo(
            &ref, 0, (uint32_t)index, kDNSServiceProtocol_IPv4, "localhost", address_told, &ask);
        printf("interface index=%d error=%d\n", index, got);
        if (got == kDNSServiceErr_NoError)
            DNSServiceRefDeallocate(ref);
    }
}

// ---- R529: how long a name takes that the daemon knows ----

static int compare(const void *a, const void *b)
{
    const double left = *(const double *)a, right = *(const double *)b;
    return left < right ? -1 : left > right;
}

static void speed(void)
{
    static double took[TURNS];
    struct ask ask;

    for (int i = 0; i < TURNS; i++)
        took[i] = ask_for("localhost", kDNSServiceFlagsReturnIntermediates,
                          kDNSServiceProtocol_IPv4, 1, &ask);
    qsort(took, TURNS, sizeof took[0], compare);
    printf("speed of=library median-us=%.0f p95-us=%.0f\n", took[TURNS / 2] * 1000,
           took[TURNS * 95 / 100] * 1000);
    for (int i = 0; i < TURNS; i++) {
        const struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
        struct addrinfo *list = NULL;
        const double begin = now_ms();
        if (getaddrinfo("localhost", NULL, &want, &list) == 0)
            freeaddrinfo(list);
        took[i] = now_ms() - begin;
    }
    qsort(took, TURNS, sizeof took[0], compare);
    printf("speed of=getaddrinfo median-us=%.0f p95-us=%.0f\n", took[TURNS / 2] * 1000,
           took[TURNS * 95 / 100] * 1000);
}

int main(void)
{
    static const char *const names[] = {
        "localhost",
        "LOCALHOST.",
        "x.localhost",
        "broadcasthost",
        "nothing.invalid",
        "single-label-that-nobody-has",
        "nobody-has-this.local",
        "192.0.2.1",
        "0xc0000201",
        "2001:db8::1",
        "192.0.2",
        "a..b",
        "",
    };

    setvbuf(stdout, NULL, _IOLBF, 0);
    job();
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        look_up("lookup", names[i]);
    look_up("lookup-again", "nothing.invalid");
    answers();
    connections();
    version();
    speed();
    return 0;
}
