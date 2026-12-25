/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <resolv.h>: the resolver interface as documented in
 * resolver(5) and res_init(3). The functions are exported by libsystem_info,
 * not built yet; Libc's nsap_addr.c only needs the header to exist
 * (Docs/spec/libsystem_c-headers.md).
 */

#ifndef _RESOLV_H_
#define _RESOLV_H_

#include <arpa/nameser.h>
#include <netinet/in.h>
#include <sys/cdefs.h>
#include <sys/socket.h>
#include <sys/types.h>

#define RES_TIMEOUT 5
#define RES_MAXNDOTS 15
#define RES_MAXRETRANS 30
#define RES_MAXRETRY 5
#define RES_DFLRETRY 2

struct __res_state {
    int retrans;
    int retry;
    unsigned long options;
    int nscount;
    struct sockaddr_in nsaddr_list[1];
    unsigned short id;
};

extern struct __res_state _res;

__BEGIN_DECLS

int res_init(void);
int res_query(const char *, int, int, unsigned char *, int);
int res_search(const char *, int, int, unsigned char *, int);
int res_mkquery(int, const char *, int, int, const unsigned char *, int, const unsigned char *,
                unsigned char *, int);
int res_send(const unsigned char *, int, unsigned char *, int);
int dn_comp(const char *, unsigned char *, int, unsigned char **, unsigned char **);
int dn_expand(const unsigned char *, const unsigned char *, const unsigned char *, char *, int);

__END_DECLS

#endif /* _RESOLV_H_ */
