/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ESP with AES-GCM and the IV in the packet (RFC 4106), from lo0 to lo0. What is sent arrives and
 * each IV follows the one before; a packet that was changed on its way does not arrive.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libkern/OSByteOrder.h>
#include <net/bpf.h>
#include <net/if.h>
#include <net/pfkeyv2.h>
#include <netinet/in.h>
#include <netinet/in_var.h>
#include <netinet/ip.h>
#include <netinet/udp.h>
#include <netinet6/ipsec.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

#include "check.h"

#define PORT 7000
#define SPI 0x1234
#define MESSAGES 3

/* What follows the IP header of an ESP packet (RFC 4303). */
struct esp_header {
    uint32_t spi;
    uint32_t sequence;
    uint64_t iv;
} __attribute__((packed));

struct packet {
    size_t length;
    unsigned char bytes[2048];
};

/* A PF_KEY message (RFC 2367): a header, and extensions of whole 8-byte units. */
struct message {
    size_t length;
    _Alignas(8) unsigned char bytes[512];
};

static const struct sockaddr_in receiver_address = {
    .sin_len = sizeof(struct sockaddr_in),
    .sin_family = AF_INET,
    .sin_port = OSSwapHostToBigConstInt16(PORT),
    .sin_addr.s_addr = OSSwapHostToBigConstInt32(INADDR_LOOPBACK),
};
static const size_t lengths[MESSAGES] = {1, 100, 1300};

static int key_socket;
static int sender;
static int receiver;
static int raw;
static int capture;

static void begin(struct message *m, uint8_t type, uint8_t sa_type)
{
    const struct sadb_msg header = {.sadb_msg_version = PF_KEY_V2,
                                    .sadb_msg_type = type,
                                    .sadb_msg_satype = sa_type,
                                    .sadb_msg_pid = (uint32_t)getpid()};

    memset(m, 0, sizeof(*m));
    memcpy(m->bytes, &header, sizeof(header));
    m->length = sizeof(header);
}

/* Each extension starts with its length in units, which is known here only. */
static void add(struct message *m, const void *head, size_t head_length, const void *tail,
                size_t tail_length)
{
    const size_t length = (head_length + tail_length + 7) / 8 * 8;
    const uint16_t units = (uint16_t)(length / 8);

    memcpy(m->bytes + m->length, head, head_length);
    if (tail_length != 0)
        memcpy(m->bytes + m->length + head_length, tail, tail_length);
    memcpy(m->bytes + m->length, &units, sizeof(units));
    m->length += length;
}

static void add_address(struct message *m, uint16_t type, uint8_t protocol, uint16_t port)
{
    const struct sadb_address address = {
        .sadb_address_exttype = type, .sadb_address_proto = protocol, .sadb_address_prefixlen = 32};
    struct sockaddr_in in = receiver_address;

    in.sin_port = htons(port);
    add(m, &address, sizeof(address), &in, sizeof(in));
}

/* The kernel answers with the same message and an error number. */
static int ask(struct message *m)
{
    struct sadb_msg *const header = (struct sadb_msg *)m->bytes;
    const uint8_t type = header->sadb_msg_type;

    header->sadb_msg_len = (uint16_t)(m->length / 8);
    if (send(key_socket, m->bytes, m->length, 0) != (ssize_t)m->length)
        return errno;
    do {
        if (recv(key_socket, m->bytes, sizeof(m->bytes), 0) < (ssize_t)sizeof(*header))
            return errno;
    } while (header->sadb_msg_type != type || header->sadb_msg_pid != (uint32_t)getpid());
    return header->sadb_msg_errno;
}

static int association(void)
{
    /* AES-128, and the four bytes of salt that begin each nonce. */
    static const unsigned char secret[20] = "sixteen + 4 bytes.";
    /* Without a replay window: xnu counts what an association sent and received together, so
     * one that has both ends would refuse its own packets. */
    const struct sadb_sa sa = {.sadb_sa_exttype = SADB_EXT_SA,
                               .sadb_sa_spi = htonl(SPI),
                               .sadb_sa_state = SADB_SASTATE_MATURE,
                               .sadb_sa_encrypt = SADB_X_EALG_AES_GCM};
    const struct sadb_x_sa2 transport = {.sadb_x_sa2_exttype = SADB_X_EXT_SA2,
                                         .sadb_x_sa2_mode = IPSEC_MODE_TRANSPORT};
    const struct sadb_key key = {.sadb_key_exttype = SADB_EXT_KEY_ENCRYPT,
                                 .sadb_key_bits = 8 * sizeof(secret)};
    struct message m;

    begin(&m, SADB_ADD, SADB_SATYPE_ESP);
    add(&m, &sa, sizeof(sa), NULL, 0);
    add(&m, &transport, sizeof(transport), NULL, 0);
    add_address(&m, SADB_EXT_ADDRESS_SRC, IPPROTO_IP, 0);
    add_address(&m, SADB_EXT_ADDRESS_DST, IPPROTO_IP, 0);
    add(&m, &key, sizeof(key), secret, sizeof(secret));
    return ask(&m);
}

/* What goes to the receiver has to go through ESP. */
static int policy(void)
{
    const struct sadb_x_policy out = {.sadb_x_policy_exttype = SADB_X_EXT_POLICY,
                                      .sadb_x_policy_type = IPSEC_POLICY_IPSEC,
                                      .sadb_x_policy_dir = IPSEC_DIR_OUTBOUND};
    const struct sadb_x_ipsecrequest esp = {.sadb_x_ipsecrequest_len = sizeof(esp),
                                            .sadb_x_ipsecrequest_proto = IPPROTO_ESP,
                                            .sadb_x_ipsecrequest_mode = IPSEC_MODE_TRANSPORT,
                                            .sadb_x_ipsecrequest_level = IPSEC_LEVEL_REQUIRE};
    struct message m;

    begin(&m, SADB_X_SPDADD, SADB_SATYPE_UNSPEC);
    add_address(&m, SADB_EXT_ADDRESS_SRC, IPPROTO_UDP, 0);
    add_address(&m, SADB_EXT_ADDRESS_DST, IPPROTO_UDP, PORT);
    add(&m, &out, sizeof(out), &esp, sizeof(esp));
    return ask(&m);
}

static int flush(uint8_t type)
{
    struct message m;

    begin(&m, type, SADB_SATYPE_UNSPEC);
    return ask(&m);
}

static int loopback_up(void)
{
    struct ifaliasreq alias = {.ifra_name = "lo0"};
    struct ifreq request = {.ifr_name = "lo0"};
    struct sockaddr_in address = receiver_address;

    address.sin_port = 0;
    memcpy(&alias.ifra_addr, &address, sizeof(address));
    address.sin_addr.s_addr = htonl(IN_CLASSA_NET);
    memcpy(&alias.ifra_mask, &address, sizeof(address));
    if (ioctl(sender, SIOCAIFADDR, &alias) != 0 || ioctl(sender, SIOCGIFFLAGS, &request) != 0)
        return 0;
    request.ifr_flags |= IFF_UP;
    return ioctl(sender, SIOCSIFFLAGS, &request) == 0;
}

static int open_capture(void)
{
    struct ifreq request = {.ifr_name = "lo0"};
    const struct timeval limit = {1, 0};
    const u_int on = 1;

    capture = open("/dev/bpf0", O_RDONLY);
    return capture >= 0 && ioctl(capture, BIOCSETIF, &request) == 0 &&
           ioctl(capture, BIOCIMMEDIATE, &on) == 0 && ioctl(capture, BIOCSRTIMEOUT, &limit) == 0;
}

/* The next ESP packet of the association, as it went over lo0. */
static int captured(struct packet *packet)
{
    static _Alignas(8) unsigned char buffer[1 << 16];
    static size_t length;
    static size_t at;
    u_int size;

    if (ioctl(capture, BIOCGBLEN, &size) != 0 || size > sizeof(buffer))
        return 0;
    for (int reads = 0; reads < 10;) {
        struct bpf_hdr header;
        struct ip ip;
        struct esp_header esp;
        const unsigned char *frame;

        if (at >= length) {
            const ssize_t n = read(capture, buffer, size);

            if (n < 0)
                return 0;
            reads++;
            length = (size_t)n;
            at = 0;
            continue;
        }
        memcpy(&header, buffer + at, sizeof(header));
        /* lo0 puts four bytes, the address family, before the packet. */
        frame = buffer + at + header.bh_hdrlen + 4;
        at += BPF_WORDALIGN(header.bh_hdrlen + header.bh_caplen);
        if (header.bh_caplen < 4 + sizeof(ip) + sizeof(esp))
            continue;
        memcpy(&ip, frame, sizeof(ip));
        memcpy(&esp, frame + sizeof(ip), sizeof(esp));
        if (ip.ip_v != 4 || ip.ip_hl != 5 || ip.ip_p != IPPROTO_ESP || esp.spi != htonl(SPI))
            continue;
        packet->length = header.bh_caplen - 4;
        if (packet->length > sizeof(packet->bytes))
            return 0;
        memcpy(packet->bytes, frame, packet->length);
        return 1;
    }
    return 0;
}

/* Sends the packet once more, as whoever sits between the two ends could. */
static int inject(const struct packet *packet)
{
    struct packet copy = *packet;
    struct ip ip;

    /* A raw socket takes these two in the order of the host. */
    memcpy(&ip, copy.bytes, sizeof(ip));
    ip.ip_len = ntohs(ip.ip_len);
    ip.ip_off = ntohs(ip.ip_off);
    memcpy(copy.bytes, &ip, sizeof(ip));
    return sendto(raw, copy.bytes, copy.length, 0, (const struct sockaddr *)&receiver_address,
                  sizeof(receiver_address)) == (ssize_t)copy.length;
}

/* ESP does not wait for memory, so the first packets after boot may find none (ENOBUFS). */
static int send_text(const void *text, size_t length)
{
    for (int tries = 0; tries < 10; tries++) {
        if (sendto(sender, text, length, 0, (const struct sockaddr *)&receiver_address,
                   sizeof(receiver_address)) == (ssize_t)length)
            return 1;
        if (errno != ENOBUFS)
            return 0;
        usleep(100000);
    }
    return 0;
}

/* The next message that arrives is this one. */
static int arrives(const void *text, size_t length)
{
    unsigned char got[2048];

    return recv(receiver, got, sizeof(got), 0) == (ssize_t)length && memcmp(got, text, length) == 0;
}

static uint64_t refused(void)
{
    struct ipsecstat stats;
    size_t size = sizeof(stats);

    return sysctlbyname("net.inet.ipsec.stats", &stats, &size, NULL, 0) == 0 ? stats.in_espauthfail
                                                                             : UINT64_MAX;
}

int main(void)
{
    static struct packet packets[MESSAGES];
    static unsigned char texts[MESSAGES][2048];
    const struct packet *const last = &packets[MESSAGES - 1];
    const struct timeval limit = {30, 0};
    const int on = 1;
    struct esp_header sent[MESSAGES];
    uint64_t before;

    key_socket = socket(PF_KEY, SOCK_RAW, PF_KEY_V2);
    sender = socket(AF_INET, SOCK_DGRAM, 0);
    receiver = socket(AF_INET, SOCK_DGRAM, 0);
    raw = socket(AF_INET, SOCK_RAW, IPPROTO_RAW);
    CHECK(key_socket >= 0 && sender >= 0 && receiver >= 0 && raw >= 0);
    CHECK(loopback_up());
    CHECK(open_capture());
    CHECK(setsockopt(raw, IPPROTO_IP, IP_HDRINCL, &on, sizeof(on)) == 0);
    CHECK(setsockopt(key_socket, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)) == 0);
    CHECK(setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)) == 0);
    /* The checksum of UDP would find a changed text as well, and hide that ESP did not. */
    CHECK(setsockopt(sender, IPPROTO_UDP, UDP_NOCKSUM, &on, sizeof(on)) == 0);
    CHECK(bind(receiver, (const struct sockaddr *)&receiver_address, sizeof(receiver_address)) ==
          0);
    CHECK(association() == 0);
    CHECK(policy() == 0);
    if (failures != 0)
        return finish("ipsec");

    for (int i = 0; i < MESSAGES; i++) {
        memset(texts[i], 'a' + i, lengths[i]);
        CHECK(send_text(texts[i], lengths[i]));
        CHECK(arrives(texts[i], lengths[i]));
        CHECK(captured(&packets[i]));
        memcpy(&sent[i], packets[i].bytes + sizeof(struct ip), sizeof(sent[i]));
        if (i > 0) {
            const uint32_t step = ntohl(sent[i].sequence) - ntohl(sent[i - 1].sequence);

            /* Both count the packets, so the IV grows as the sequence number does. */
            CHECK(step > 0 && step < 100);
            CHECK(OSSwapBigToHostInt64(sent[i].iv) - OSSwapBigToHostInt64(sent[i - 1].iv) == step);
        }
    }
    if (failures != 0)
        return finish("ipsec");

    /* The message behind a changed packet is the first to arrive. */
    before = refused();
    CHECK(before != UINT64_MAX);
    {
        const size_t header = sizeof(struct ip) + sizeof(struct esp_header);
        const size_t changed[] = {last->length - 1, header + 100, header - 1};

        for (size_t i = 0; i < sizeof(changed) / sizeof(changed[0]); i++) {
            struct packet copy = *last;

            copy.bytes[changed[i]] ^= 1; /* the tag, the text, the IV */
            CHECK(inject(&copy));
            CHECK(send_text("behind", 6));
            CHECK(arrives("behind", 6));
            CHECK(refused() == before + i + 1);
        }
    }
    CHECK(inject(last));
    CHECK(arrives(texts[MESSAGES - 1], lengths[MESSAGES - 1]));

    CHECK(flush(SADB_X_SPDFLUSH) == 0);
    CHECK(flush(SADB_FLUSH) == 0);
    return finish("ipsec");
}
