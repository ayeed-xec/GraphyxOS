/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <arpa/nameser.h>: the DNS message size constants Libc's
 * inet_ntop, inet_pton, inet_net_pton and nsap_addr use. The resolver
 * interface itself belongs to libsystem_info (Docs/spec/libsystem_c-headers.md).
 */

#ifndef _ARPA_NAMESER_H_
#define _ARPA_NAMESER_H_

#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

#define NS_INT8SZ 1
#define NS_INT16SZ 2
#define NS_INT32SZ 4
#define NS_INADDRSZ 4
#define NS_IN6ADDRSZ 16
#define NS_MAXDNAME 1025
#define NS_MAXCDNAME 255
#define NS_MAXLABEL 63
#define NS_PACKETSZ 512
#define NS_MAXMSG 65535
#define NS_HFIXEDSZ 12
#define NS_QFIXEDSZ 4
#define NS_RRFIXEDSZ 10

#define NS_GET8(p) (*(const unsigned char *)(p))
#define NS_GET16(s, cp)                                                                            \
    do {                                                                                           \
        const unsigned char *t_cp = (const unsigned char *)(cp);                                   \
        (s) = ((u_int16_t)t_cp[0] << 8) | ((u_int16_t)t_cp[1]);                                    \
        (cp) += NS_INT16SZ;                                                                        \
    } while (0)
#define NS_GET32(l, cp)                                                                            \
    do {                                                                                           \
        const unsigned char *t_cp = (const unsigned char *)(cp);                                   \
        (l) = ((u_int32_t)t_cp[0] << 24) | ((u_int32_t)t_cp[1] << 16) |                            \
              ((u_int32_t)t_cp[2] << 8) | ((u_int32_t)t_cp[3]);                                    \
        (cp) += NS_INT32SZ;                                                                        \
    } while (0)
#define NS_PUT16(s, cp)                                                                            \
    do {                                                                                           \
        u_int16_t t_s = (u_int16_t)(s);                                                            \
        unsigned char *t_cp = (unsigned char *)(cp);                                               \
        *t_cp++ = (unsigned char)(t_s >> 8);                                                       \
        *t_cp++ = (unsigned char)(t_s & 0xff);                                                     \
        (cp) = t_cp;                                                                               \
    } while (0)
#define NS_PUT32(l, cp)                                                                            \
    do {                                                                                           \
        u_int32_t t_l = (u_int32_t)(l);                                                            \
        unsigned char *t_cp = (unsigned char *)(cp);                                               \
        *t_cp++ = (unsigned char)(t_l >> 24);                                                      \
        *t_cp++ = (unsigned char)((t_l >> 16) & 0xff);                                             \
        *t_cp++ = (unsigned char)((t_l >> 8) & 0xff);                                              \
        *t_cp++ = (unsigned char)(t_l & 0xff);                                                     \
        (cp) = t_cp;                                                                               \
    } while (0)

__END_DECLS

#endif /* _ARPA_NAMESER_H_ */
