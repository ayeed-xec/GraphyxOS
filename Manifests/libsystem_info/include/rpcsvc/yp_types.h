/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <rpcsvc/yp_types.h> for libsystem_info: the protocol value types the NIS
 * XDR routines in the pinned tree take by pointer. domainname/mapname/
 * peername/ypstat are plain typedefs in the historical BSD rpcsvc headers
 * this code was written against; the wire encoders only pass char and
 * u_int buffers as them.
 *
 * keydat/valdat: the datum payloads of ypreq_key/ypresp_val. The encoders
 * xdr_bytes their len/val members, so they are two-member structs with the
 * member names the encoders use (the pinned tree's datum has dptr/dsize and
 * is not what they take).
 */

#ifndef _RPCSVC_YP_TYPES_H_
#define _RPCSVC_YP_TYPES_H_

typedef char domainname;
typedef char mapname;
typedef char peername;
typedef unsigned int ypstat;

typedef struct {
    int valdat_len;
    char *valdat_val;
} valdat;

typedef struct {
    int keydat_len;
    char *keydat_val;
} keydat;

#endif /* _RPCSVC_YP_TYPES_H_ */
