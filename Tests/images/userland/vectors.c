/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel leaves a program's vector registers alone (ADR-313). When an x86_64 thread enters
 * the kernel, xnu saves none of them; it does so when it switches to another thread. Kernel code
 * that uses them destroys what the program has there, unless it saves them itself, and the crypto
 * library that is linked into the kernel (Kernel/libcc_kext) has such code.
 *
 * Each check fills every vector register, does one thing that makes the kernel run its crypto,
 * and compares. All of it is one piece of assembly, so the compiler cannot use a register between.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <net/pfkeyv2.h>
#include <netinet/in.h>
#include <netinet/in_var.h>
#include <netinet6/ipsec.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include "check.h"

/* Part of the text of this program, which is signed. The kernel hashes each page of it at the
 * first fault on it (vm_page_validate_cs), so every part is good for one check. */
#define PART (1u << 20)
#define PARTS 2
__attribute__((section("__TEXT,__const"),
               aligned(16384))) static const unsigned char pages[PARTS][PART] = {{1}, {1}};

#define REGISTERS_SIZE 512

/* What to do while the registers hold their values. The assembly reads it by offset. */
struct work {
    unsigned char in[REGISTERS_SIZE];
    unsigned char out[REGISTERS_SIZE];
    const unsigned char *page; /* read one byte in each of `count` pages */
    uint64_t count;
    uint64_t stride;
    uint64_t calls; /* this system call, `calls` times */
    uint64_t number;
    uint64_t arguments[6];
    uint64_t failed; /* how many of them returned an error */
    uint64_t rounds; /* an empty loop, for interrupts to arrive in */
    uint64_t spoil;  /* clear one register: the check itself has to see that */
};

#define OFFSETS                                                                                    \
    [page] "i"(offsetof(struct work, page)), [count] "i"(offsetof(struct work, count)),            \
        [stride] "i"(offsetof(struct work, stride)), [calls] "i"(offsetof(struct work, calls)),    \
        [number] "i"(offsetof(struct work, number)),                                               \
        [arguments] "i"(offsetof(struct work, arguments)),                                         \
        [failed] "i"(offsetof(struct work, failed)), [rounds] "i"(offsetof(struct work, rounds)),  \
        [spoil] "i"(offsetof(struct work, spoil))

#if defined(__x86_64__)

#define REGISTERS 16
#define WIDTH 32
#define EACH(op)                                                                                   \
    op(0) op(1) op(2) op(3) op(4) op(5) op(6) op(7) op(8) op(9) op(10) op(11) op(12) op(13) op(14) \
        op(15)
#define LOAD(n) "vmovdqu 32*" #n "(%%rbx), %%ymm" #n "\n\t"
#define STORE(n) "vmovdqu %%ymm" #n ", 512+32*" #n "(%%rbx)\n\t"

static void cpuid(uint32_t leaf, uint32_t r[4])
{
    __asm__ __volatile__("cpuid"
                         : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3])
                         : "a"(leaf), "c"(0));
}

/* AVX for the registers here; AVX2 and the SHA extensions are what the library chooses its
 * vector code by. Without them this program would pass and say nothing. */
static int has_vector_crypto(void)
{
    uint32_t r[4];
    uint32_t low;
    uint32_t high;

    cpuid(1, r);
    if ((r[2] & (1u << 27)) == 0 || (r[2] & (1u << 25)) == 0)
        return 0;
    __asm__ __volatile__("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    cpuid(7, r);
    return (low & 6) == 6 && (r[1] & (1u << 5)) != 0 && (r[1] & (1u << 29)) != 0;
}

static void hold(struct work *work)
{
    __asm__ __volatile__(EACH(LOAD)
                         /* the pages */
                         "movq %c[page](%%rbx), %%r12\n\t"
                         "movq %c[count](%%rbx), %%r13\n"
                         "1:\n\t"
                         "testq %%r13, %%r13\n\t"
                         "jz 2f\n\t"
                         "movb (%%r12), %%al\n\t"
                         "addq %c[stride](%%rbx), %%r12\n\t"
                         "decq %%r13\n\t"
                         "jmp 1b\n"
                         /* the calls */
                         "2:\n\t"
                         "movq %c[calls](%%rbx), %%r13\n"
                         "3:\n\t"
                         "testq %%r13, %%r13\n\t"
                         "jz 4f\n\t"
                         "movq %c[arguments](%%rbx), %%rdi\n\t"
                         "movq 8+%c[arguments](%%rbx), %%rsi\n\t"
                         "movq 16+%c[arguments](%%rbx), %%rdx\n\t"
                         "movq 24+%c[arguments](%%rbx), %%r10\n\t"
                         "movq 32+%c[arguments](%%rbx), %%r8\n\t"
                         "movq 40+%c[arguments](%%rbx), %%r9\n\t"
                         "movq %c[number](%%rbx), %%rax\n\t"
                         "orq $0x2000000, %%rax\n\t"
                         "syscall\n\t"
                         "adcq $0, %c[failed](%%rbx)\n\t"
                         "decq %%r13\n\t"
                         "jmp 3b\n"
                         /* the interrupts */
                         "4:\n\t"
                         "movq %c[rounds](%%rbx), %%r13\n"
                         "5:\n\t"
                         "testq %%r13, %%r13\n\t"
                         "jz 6f\n\t"
                         "decq %%r13\n\t"
                         "jmp 5b\n"
                         "6:\n\t"
                         "cmpq $0, %c[spoil](%%rbx)\n\t"
                         "je 7f\n\t"
                         "vpxor %%xmm9, %%xmm9, %%xmm9\n"
                         "7:\n\t" EACH(STORE) "vzeroupper"
                         :
                         : "b"(work), OFFSETS
                         : "rax", "rcx", "rdx", "rdi", "rsi", "r8", "r9", "r10", "r11", "r12",
                           "r13", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
                           "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
                           "cc", "memory");
}

#elif defined(__arm64__)

#define REGISTERS 32
#define WIDTH 16
#define EACH(op)                                                                                   \
    op(0, 1) op(2, 3) op(4, 5) op(6, 7) op(8, 9) op(10, 11) op(12, 13) op(14, 15) op(16, 17)       \
        op(18, 19) op(20, 21) op(22, 23) op(24, 25) op(26, 27) op(28, 29) op(30, 31)
#define LOAD(a, b) "ldp q" #a ", q" #b ", [x19, #16*" #a "]\n\t"
#define STORE(a, b) "stp q" #a ", q" #b ", [x19, #512+16*" #a "]\n\t"

/* The processor of the smoke test has the instructions, and a program cannot ask it. */
static int has_vector_crypto(void)
{
    return 1;
}

static void hold(struct work *work)
{
    register struct work *base __asm__("x19") = work;

    __asm__ __volatile__(EACH(LOAD)
                         /* the pages */
                         "ldr x20, [x19, #%c[page]]\n\t"
                         "ldr x21, [x19, #%c[count]]\n\t"
                         "ldr x22, [x19, #%c[stride]]\n"
                         "1:\n\t"
                         "cbz x21, 2f\n\t"
                         "ldrb w0, [x20]\n\t"
                         "add x20, x20, x22\n\t"
                         "sub x21, x21, #1\n\t"
                         "b 1b\n"
                         /* the calls */
                         "2:\n\t"
                         "ldr x21, [x19, #%c[calls]]\n\t"
                         "mov x22, #0\n"
                         "3:\n\t"
                         "cbz x21, 4f\n\t"
                         "ldr x0, [x19, #%c[arguments]]\n\t"
                         "ldr x1, [x19, #8+%c[arguments]]\n\t"
                         "ldr x2, [x19, #16+%c[arguments]]\n\t"
                         "ldr x3, [x19, #24+%c[arguments]]\n\t"
                         "ldr x4, [x19, #32+%c[arguments]]\n\t"
                         "ldr x5, [x19, #40+%c[arguments]]\n\t"
                         "ldr x16, [x19, #%c[number]]\n\t"
                         "svc #0x80\n\t"
                         "cinc x22, x22, cs\n\t"
                         "sub x21, x21, #1\n\t"
                         "b 3b\n"
                         "4:\n\t"
                         "str x22, [x19, #%c[failed]]\n\t"
                         /* the interrupts */
                         "ldr x21, [x19, #%c[rounds]]\n"
                         "5:\n\t"
                         "cbz x21, 6f\n\t"
                         "sub x21, x21, #1\n\t"
                         "b 5b\n"
                         "6:\n\t"
                         "ldr x21, [x19, #%c[spoil]]\n\t"
                         "cbz x21, 7f\n\t"
                         "movi v9.2d, #0\n"
                         "7:\n\t" EACH(STORE)
                         :
                         : "r"(base), OFFSETS
                         : "x0", "x1", "x2", "x3", "x4", "x5", "x16", "x17", "x20", "x21", "x22",
                           "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11",
                           "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19", "v20", "v21",
                           "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31",
                           "cc", "memory");
}

#endif

_Static_assert(REGISTERS *WIDTH == REGISTERS_SIZE, "the assembly has `out` at offset 512");
_Static_assert(offsetof(struct work, out) == 512, "the assembly has `out` at offset 512");

/* How many registers `work` changed; names them. */
static int changed(const char *what, struct work *work)
{
    int count = 0;

    for (size_t i = 0; i < REGISTERS_SIZE; i++)
        work->in[i] = (unsigned char)(i * 37 + 1);
    memset(work->out, 0, REGISTERS_SIZE);
    work->failed = 0;
    hold(work);
    for (int i = 0; i < REGISTERS; i++) {
        if (memcmp(work->in + i * WIDTH, work->out + i * WIDTH, WIDTH) != 0) {
            count++;
            printf("vectors: %s changed register %d\n", what, i);
        }
    }
    return count;
}

static long faults(void)
{
    struct rusage usage;

    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return -1;
    return usage.ru_minflt + usage.ru_majflt;
}

/* Reads every page of one part for the first time. */
static void read_part(const char *what, int part)
{
    const uint64_t size = (uint64_t)getpagesize();
    struct work work = {.page = pages[part], .count = PART / size, .stride = size};
    const long before = faults();

    CHECK(changed(what, &work) == 0);
    /* Else the pages were there already and the kernel had nothing to hash. */
    CHECK(faults() - before >= (long)(PART / size));
}

static atomic_int stop;
static atomic_long filled;

/* Keeps the kernel's generator busy while main() has its registers full. */
static void *ask(void *unused)
{
    unsigned char bytes[256];

    while (!atomic_load(&stop)) {
        if (getentropy(bytes, sizeof(bytes)) == 0)
            atomic_fetch_add(&filled, 1);
    }
    return unused;
}

#define SPI 0x6772
#define DATAGRAMS 4

static struct sockaddr_in loopback(uint16_t port)
{
    struct sockaddr_in address = {.sin_len = sizeof(address), .sin_family = AF_INET};

    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

/* 127.0.0.1 on lo0. Nothing else configures the network of this image. */
static int start_loopback(void)
{
    struct ifaliasreq alias = {.ifra_name = "lo0"};
    struct ifreq request = {.ifr_name = "lo0"};
    struct sockaddr_in address = loopback(0);
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int ok;

    memcpy(&alias.ifra_addr, &address, sizeof(address));
    address.sin_addr.s_addr = htonl(IN_CLASSA_NET);
    memcpy(&alias.ifra_mask, &address, sizeof(address));
    ok = fd >= 0 && ioctl(fd, SIOCAIFADDR, &alias) == 0 && ioctl(fd, SIOCGIFFLAGS, &request) == 0;
    request.ifr_flags |= IFF_UP;
    ok = ok && ioctl(fd, SIOCSIFFLAGS, &request) == 0;
    if (!ok)
        printf("vectors: lo0: %s\n", strerror(errno));
    close(fd);
    return ok;
}

/* Lengths in PF_KEY messages are in units of 8 bytes. */
#define UNITS(type) (sizeof(type) / 8)

struct address {
    struct sadb_address header;
    struct sockaddr_in address;
};

/* The security association that both ends of the loopback use: ESP with AES-GCM. The nonce is made
 * of the sequence number (RFC 8750), not sent with each packet: ccgcm_inc_iv of the library, which
 * the kernel needs for the other form, does not work yet. There is no replay window, because what
 * one end sends and the other receives would count twice in it. */
static int add_association(void)
{
    struct {
        struct sadb_msg message;
        struct sadb_sa association;
        struct sadb_x_sa2 more;
        struct address source;
        struct address destination;
        struct {
            struct sadb_key header;
            unsigned char bytes[24]; /* 16 of the key, 4 of the salt, 4 to fill the unit */
        } key;
    } add = {
        .message = {.sadb_msg_version = PF_KEY_V2,
                    .sadb_msg_type = SADB_ADD,
                    .sadb_msg_satype = SADB_SATYPE_ESP,
                    .sadb_msg_len = UNITS(add),
                    .sadb_msg_seq = 1,
                    .sadb_msg_pid = (uint32_t)getpid()},
        .association = {.sadb_sa_len = UNITS(add.association),
                        .sadb_sa_exttype = SADB_EXT_SA,
                        .sadb_sa_spi = htonl(SPI),
                        .sadb_sa_replay = 0,
                        .sadb_sa_state = SADB_SASTATE_MATURE,
                        .sadb_sa_auth = SADB_AALG_NONE,
                        .sadb_sa_encrypt = SADB_X_EALG_AES_GCM,
                        .sadb_sa_flags = SADB_X_EXT_IIV},
        .more = {.sadb_x_sa2_len = UNITS(add.more),
                 .sadb_x_sa2_exttype = SADB_X_EXT_SA2,
                 .sadb_x_sa2_mode = IPSEC_MODE_TRANSPORT},
        .source = {{.sadb_address_len = UNITS(add.source),
                    .sadb_address_exttype = SADB_EXT_ADDRESS_SRC,
                    .sadb_address_proto = IPSEC_ULPROTO_ANY,
                    .sadb_address_prefixlen = 32},
                   loopback(0)},
        .destination = {{.sadb_address_len = UNITS(add.destination),
                         .sadb_address_exttype = SADB_EXT_ADDRESS_DST,
                         .sadb_address_proto = IPSEC_ULPROTO_ANY,
                         .sadb_address_prefixlen = 32},
                        loopback(0)},
        .key = {{.sadb_key_len = UNITS(add.key),
                 .sadb_key_exttype = SADB_EXT_KEY_ENCRYPT,
                 .sadb_key_bits = 160},
                {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20}},
    };
    union {
        struct sadb_msg message;
        unsigned char bytes[1024];
    } answer = {.message = {.sadb_msg_errno = 0xff}};
    const int fd = socket(PF_KEY, SOCK_RAW, PF_KEY_V2);
    int ok = fd >= 0 && send(fd, &add, sizeof(add), 0) == sizeof(add) &&
             recv(fd, &answer, sizeof(answer), 0) >= (ssize_t)sizeof(answer.message);

    if (!ok || answer.message.sadb_msg_errno != 0) {
        printf("vectors: the association: %s\n",
               strerror(ok ? answer.message.sadb_msg_errno : errno));
        ok = 0;
    }
    close(fd);
    return ok;
}

static uint64_t encrypted(void)
{
    struct ipsecstat statistics;
    size_t size = sizeof(statistics);

    if (sysctlbyname("net.inet.ipsec.stats", &statistics, &size, NULL, 0) != 0)
        return UINT64_MAX;
    return statistics.out_esphist[SADB_X_EALG_AES_GCM];
}

/* Datagrams that the kernel encrypts within sendto, on this thread. */
static void send_encrypted(void)
{
    static unsigned char datagram[1024];
    static unsigned char received[sizeof(datagram)];
    struct {
        struct sadb_x_policy header;
        struct sadb_x_ipsecrequest request;
    } policy = {
        .header = {.sadb_x_policy_len = UNITS(policy),
                   .sadb_x_policy_exttype = SADB_X_EXT_POLICY,
                   .sadb_x_policy_type = IPSEC_POLICY_IPSEC,
                   .sadb_x_policy_dir = IPSEC_DIR_OUTBOUND},
        .request = {.sadb_x_ipsecrequest_len = sizeof(policy.request),
                    .sadb_x_ipsecrequest_proto = IPPROTO_ESP,
                    .sadb_x_ipsecrequest_mode = IPSEC_MODE_TRANSPORT,
                    .sadb_x_ipsecrequest_level = IPSEC_LEVEL_REQUIRE},
    };
    struct sockaddr_in address = loopback(4500 + 1);
    const struct timeval patience = {.tv_sec = 20};
    struct work work = {.calls = DATAGRAMS, .number = SYS_sendto, .arguments = {0, 0, 0, 0, 0, 0}};
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    uint64_t before;
    int same = 0;

    for (size_t i = 0; i < sizeof(datagram); i++)
        datagram[i] = (unsigned char)(i * 7);
    CHECK(start_loopback());
    CHECK(add_association());
    CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&address, sizeof(address)) == 0);
    CHECK(setsockopt(fd, IPPROTO_IP, IP_IPSEC_POLICY, &policy, sizeof(policy)) == 0);
    CHECK(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof(patience)) == 0);
    work.arguments[0] = (uint64_t)fd;
    work.arguments[1] = (uint64_t)datagram;
    work.arguments[2] = sizeof(datagram);
    work.arguments[4] = (uint64_t)&address;
    work.arguments[5] = sizeof(address);
    before = encrypted();
    CHECK(changed("sendto through IPsec", &work) == 0);
    CHECK(work.failed == 0);
    CHECK(encrypted() - before == DATAGRAMS);
    /* What arrives was decrypted again, so the kernel's code without vectors is right too. */
    for (int i = 0; i < DATAGRAMS; i++) {
        same += recv(fd, received, sizeof(received), 0) == sizeof(datagram) &&
                memcmp(received, datagram, sizeof(datagram)) == 0;
    }
    CHECK(same == DATAGRAMS);
    close(fd);
}

int main(void)
{
    static unsigned char random[256];
    struct work nothing = {.spoil = 0};
    struct work spoil = {.spoil = 1};
    struct work entropy = {
        .calls = 200, .number = SYS_getentropy, .arguments = {(uint64_t)random, sizeof(random)}};
    struct work rounds = {.rounds = 300000000};
    pthread_t thread;
    long before;

    CHECK(has_vector_crypto());
    CHECK(changed("nothing", &nothing) == 0);
    CHECK(changed("vectors itself, on purpose,", &spoil) == 1);

    read_part("a fault on a signed page", 0);

    CHECK(changed("getentropy", &entropy) == 0);
    CHECK(entropy.failed == 0);

    /* The same with another thread that has its turns between. */
    CHECK(pthread_create(&thread, NULL, ask, NULL) == 0);
    before = atomic_load(&filled);
    CHECK(changed("an interrupt or a switch of threads", &rounds) == 0);
    CHECK(atomic_load(&filled) > before);
    read_part("a fault on a signed page, with another thread,", 1);
    atomic_store(&stop, 1);
    CHECK(pthread_join(thread, NULL) == 0);

    send_encrypted();
    return finish("vectors");
}
