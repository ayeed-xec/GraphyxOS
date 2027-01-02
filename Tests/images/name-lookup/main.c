/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The job of Tests/boot/smoke-name-lookup.sh. As root it gives the machine a loopback
 * address and /var/run, and loads the job of mDNSResponder with launchctl. An ordinary
 * user then finds names through libSystem, before and after the daemon is killed.
 */

#include <arpa/inet.h>
#include <dns_sd.h>
#include <errno.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define JOB "/private/etc/names/com.apple.mDNSResponder.plist"

enum { DAEMON_USER = 65, USER = 1001, PATIENCE = 60000 };

static unsigned checks, failures;

#define CHECK(good)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(good)) {                                                                             \
            failures++;                                                                            \
            printf("names: FAIL line %d: %s (errno %d)\n", __LINE__, #good, errno);                \
        }                                                                                          \
    } while (0)

static int64_t now_ms(void)
{
    return (int64_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000);
}

/* ---- root ---- */

static void run(const char *const *arguments)
{
    extern char **environ;
    int status = -1;
    pid_t child;

    CHECK(posix_spawn(&child, arguments[0], NULL, NULL, (char *const *)(uintptr_t)arguments,
                      environ) == 0 &&
          waitpid(child, &status, 0) == child && status == 0);
}

/* 127.0.0.1 on lo0: nothing else configures the network of this image. */
static void start_loopback(void)
{
    struct ifaliasreq alias = {.ifra_name = "lo0"};
    struct ifreq request = {.ifr_name = "lo0"};
    struct sockaddr_in address = {.sin_len = sizeof(address),
                                  .sin_family = AF_INET,
                                  .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);

    memcpy(&alias.ifra_addr, &address, sizeof(address));
    address.sin_addr.s_addr = htonl(IN_CLASSA_NET);
    memcpy(&alias.ifra_mask, &address, sizeof(address));
    CHECK(fd >= 0 && ioctl(fd, SIOCAIFADDR, &alias) == 0);
    CHECK(ioctl(fd, SIOCGIFFLAGS, &request) == 0);
    request.ifr_flags |= IFF_UP;
    CHECK(ioctl(fd, SIOCSIFFLAGS, &request) == 0);
    close(fd);
}

/* The process of the daemon and its user, 0 for none. */
static pid_t find_daemon(uid_t *user)
{
    static struct kinfo_proc all[256];
    int what[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t size = sizeof(all);

    if (sysctl(what, 3, all, &size, NULL, 0) != 0)
        return 0;
    for (size_t i = 0; i < size / sizeof(all[0]); i++)
        if (strcmp(all[i].kp_proc.p_comm, "mDNSResponder") == 0 && all[i].kp_proc.p_stat != SZOMB) {
            *user = all[i].kp_eproc.e_ucred.cr_uid;
            return all[i].kp_proc.p_pid;
        }
    return 0;
}

/* ---- the user ---- */

struct ask {
    DNSServiceRef ref;
    unsigned added, v4, v6, none;
    DNSServiceErrorType error;
    uint16_t port;
    char text[256];
};

/* Until <count> answers or an error are there. */
static void wait_for(struct ask *ask, unsigned count)
{
    const int64_t end = now_ms() + PATIENCE;

    while (ask->added < count && ask->error == 0 && now_ms() < end) {
        struct pollfd look = {.fd = DNSServiceRefSockFD(ask->ref), .events = POLLIN};

        if (poll(&look, 1, (int)(end - now_ms())) != 1)
            break;
        if (DNSServiceProcessResult(ask->ref) != kDNSServiceErr_NoError) {
            ask->error = kDNSServiceErr_ServiceNotRunning;
            break;
        }
    }
}

static void DNSSD_API address_told(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                                   DNSServiceErrorType error, const char *name,
                                   const struct sockaddr *address, uint32_t ttl, void *context)
{
    struct ask *ask = context;

    (void)ref, (void)flags, (void)interface, (void)name, (void)ttl;
    /* Each kind of address has its own answer, in any order, also when there is none. */
    if (error == kDNSServiceErr_NoSuchRecord) {
        ask->added++;
        ask->none++;
        return;
    }
    ask->error = error;
    if (error != kDNSServiceErr_NoError)
        return;
    ask->added++;
    ask->v4 += address->sa_family == AF_INET;
    ask->v6 += address->sa_family == AF_INET6;
}

static void ask_address(struct ask *ask, const char *name, unsigned count)
{
    memset(ask, 0, sizeof(*ask));
    CHECK(DNSServiceGetAddrInfo(&ask->ref, kDNSServiceFlagsReturnIntermediates, 0,
                                kDNSServiceProtocol_IPv4 | kDNSServiceProtocol_IPv6, name,
                                address_told, ask) == kDNSServiceErr_NoError);
    wait_for(ask, count);
    DNSServiceRefDeallocate(ask->ref);
}

/* What getaddrinfo finds, as text with a space after each address. */
static const char *found(const char *name)
{
    static char text[256];
    const struct addrinfo want = {.ai_socktype = SOCK_STREAM};
    struct addrinfo *list = NULL;
    const int error = getaddrinfo(name, "80", &want, &list);

    text[0] = 0;
    if (error != 0)
        return gai_strerror(error);
    for (const struct addrinfo *one = list; one != NULL; one = one->ai_next) {
        char address[NI_MAXHOST];

        if (getnameinfo(one->ai_addr, one->ai_addrlen, address, sizeof(address), NULL, 0,
                        NI_NUMERICHOST) == 0) {
            strlcat(text, address, sizeof(text));
            strlcat(text, " ", sizeof(text));
        }
    }
    freeaddrinfo(list);
    return text;
}

static void DNSSD_API registered(DNSServiceRef ref, DNSServiceFlags flags,
                                 DNSServiceErrorType error, const char *name, const char *type,
                                 const char *domain, void *context)
{
    struct ask *ask = context;

    (void)ref, (void)flags, (void)type, (void)domain;
    ask->error = error;
    ask->added++;
    strlcpy(ask->text, name, sizeof(ask->text));
}

static void DNSSD_API browsed(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                              DNSServiceErrorType error, const char *name, const char *type,
                              const char *domain, void *context)
{
    (void)interface;
    registered(ref, flags, error, name, type, domain, context);
}

static void DNSSD_API resolved(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface,
                               DNSServiceErrorType error, const char *name, const char *host,
                               uint16_t port, uint16_t size, const unsigned char *text,
                               void *context)
{
    struct ask *ask = context;

    (void)ref, (void)flags, (void)interface, (void)name, (void)host, (void)size, (void)text;
    ask->error = error;
    ask->added++;
    ask->port = ntohs(port);
}

static void names(void)
{
    struct ask ask;
    int64_t begin = now_ms();

    /* The first request starts the daemon. */
    ask_address(&ask, "file.example.com", 2);
    printf("names: the first answer came after %d ms\n", (int)(now_ms() - begin));
    CHECK(ask.error == 0 && ask.v4 == 1 && ask.v6 == 1);
    /* The second name of a line stands for the first one. */
    ask_address(&ask, "also.example.com", 2);
    CHECK(ask.error == 0 && ask.v4 == 1 && ask.v6 == 1);
    begin = now_ms();
    for (int i = 0; i < 100; i++) {
        ask_address(&ask, "one.example.com", 2);
        CHECK(ask.error == 0 && ask.v4 == 1 && ask.v6 == 0 && ask.none == 1);
    }
    printf("names: 100 more came in %d ms\n", (int)(now_ms() - begin));

    const char *both = found("file.example.com");
    printf("names: file.example.com: %s\n", both);
    CHECK(strstr(both, "198.51.100.1 ") != NULL && strstr(both, "2001:db8::1 ") != NULL);
    CHECK(strstr(found("localhost"), "127.0.0.1 ") != NULL);

    /* Without a DNS server there is an error and no wait (claim 5 of the design). */
    begin = now_ms();
    ask_address(&ask, "nothing.example.com", 2);
    CHECK(ask.error == 0 && ask.none == 2 && now_ms() - begin < PATIENCE / 2);
    printf("names: nothing.example.com: %s after %d ms\n", found("nothing.example.com"),
           (int)(now_ms() - begin));
}

/* A service of this machine, which needs multicast on the loopback interface. */
static void services(void)
{
    struct ask service = {0}, browse = {0}, resolve = {0};

    service.error = DNSServiceRegister(&service.ref, 0, 0, "Files", "_test._tcp", "local", NULL,
                                       htons(8080), 0, NULL, registered, &service);
    if (service.error != kDNSServiceErr_NoError) {
        printf("names: FAIL a service: error %d\n", service.error);
        failures++;
        return;
    }
    wait_for(&service, 1);
    CHECK(service.error == 0 && strcmp(service.text, "Files") == 0);
    CHECK(DNSServiceBrowse(&browse.ref, 0, 0, "_test._tcp", "local", browsed, &browse) ==
          kDNSServiceErr_NoError);
    wait_for(&browse, 1);
    CHECK(browse.error == 0 && strcmp(browse.text, "Files") == 0);
    CHECK(DNSServiceResolve(&resolve.ref, 0, 0, "Files", "_test._tcp", "local", resolved,
                            &resolve) == kDNSServiceErr_NoError);
    wait_for(&resolve, 1);
    CHECK(resolve.error == 0 && resolve.port == 8080);
    DNSServiceRefDeallocate(resolve.ref);
    DNSServiceRefDeallocate(browse.ref);
    DNSServiceRefDeallocate(service.ref);
}

/* All of it as an ordinary user, in a process of its own. */
static void as_user(void)
{
    int status = -1;
    pid_t child;

    fflush(stdout);
    child = fork();
    if (child == 0) {
        checks = failures = 0;
        CHECK(setgid(USER) == 0 && setuid(USER) == 0 && geteuid() == USER);
        names();
        services();
        printf("names: the user: %u checks, %u failed\n", checks, failures);
        fflush(stdout);
        _exit(failures != 0);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child && status == 0);
}

int main(void)
{
    static const char *const mount[] = {"/sbin/mount_tmpfs", "/private/var/run", NULL};
    static const char *const load[] = {"/bin/launchctl", "bootstrap", "system", JOB, NULL};
    struct stat about;
    uid_t user = 0;
    pid_t first, second;

    setvbuf(stdout, NULL, _IOLBF, 0);
    start_loopback();
    run(mount);
    run(load);
    CHECK(stat("/var/run/mDNSResponder", &about) == 0 && S_ISSOCK(about.st_mode) &&
          (about.st_mode & 0777) == 0666);
    CHECK(find_daemon(&user) == 0); /* not before someone asks */
    as_user();
    first = find_daemon(&user);
    CHECK(first > 0 && user == DAEMON_USER);

    /* A daemon that is gone comes back with the next request. */
    CHECK(kill(first, SIGKILL) == 0);
    as_user();
    second = find_daemon(&user);
    CHECK(second > 0 && second != first && user == DAEMON_USER);
    printf("names: %u checks, %u failed\n", checks, failures);
    printf("names: the end\n");
    return failures != 0;
}
