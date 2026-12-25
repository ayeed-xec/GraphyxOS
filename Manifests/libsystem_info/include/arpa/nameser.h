/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <arpa/nameser.h> for libsystem_info: the DNS header constants,
 * query types, classes, opcodes and response codes of RFC 1035 and the
 * BIND-derived nameser_compat.h, which libsystem_info's resolver includes.
 * The values and the field layout are those of the DNS wire format.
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
#define NS_CMPRSFLGS 0xc0
#define NS_DEFAULTPORT 53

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

#define ns_t_invalid 0
#define ns_t_a 1
#define ns_t_ns 2
#define ns_t_md 3
#define ns_t_mf 4
#define ns_t_cname 5
#define ns_t_soa 6
#define ns_t_mb 7
#define ns_t_mg 8
#define ns_t_mr 9
#define ns_t_null 10
#define ns_t_wks 11
#define ns_t_ptr 12
#define ns_t_hinfo 13
#define ns_t_minfo 14
#define ns_t_mx 15
#define ns_t_txt 16
#define ns_t_rp 17
#define ns_t_afsdb 18
#define ns_t_x25 19
#define ns_t_isdn 20
#define ns_t_rt 21
#define ns_t_nsap 22
#define ns_t_nsap_ptr 23
#define ns_t_sig 24
#define ns_t_key 25
#define ns_t_px 26
#define ns_t_gpos 27
#define ns_t_aaaa 28
#define ns_t_loc 29
#define ns_t_nxt 30
#define ns_t_eid 31
#define ns_t_nimloc 32
#define ns_t_srv 33
#define ns_t_atma 34
#define ns_t_naptr 35
#define ns_t_opt 41
#define ns_t_ixfr 251
#define ns_t_axfr 252
#define ns_t_mailb 253
#define ns_t_maila 254
#define ns_t_any 255

#define ns_c_in 1
#define ns_c_chaos 3
#define ns_c_hs 4
#define ns_c_none 254
#define ns_c_any 255

#define ns_o_query 0
#define ns_o_iquery 1
#define ns_o_status 2
#define ns_o_notify 4
#define ns_o_update 5

#define ns_s_zn 0
#define ns_s_pr 1
#define ns_s_ud 2
#define ns_s_ar 3

#define ns_uop_delete 1
#define ns_uop_add 2

#define ns_r_noerror 0
#define ns_r_formerr 1
#define ns_r_servfail 2
#define ns_r_nxdomain 3
#define ns_r_notimpl 4
#define ns_r_refused 5
#define ns_r_yxdomain 6
#define ns_r_yxrrset 7
#define ns_r_nxrrset 8
#define ns_r_notauth 9
#define ns_r_notzone 10

__END_DECLS

#endif /* _ARPA_NAMESER_H_ */
