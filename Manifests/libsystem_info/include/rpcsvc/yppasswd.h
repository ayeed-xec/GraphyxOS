/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <rpcsvc/yppasswd.h> for libsystem_info: the NIS password-update request
 * and response types that nis.subproj/yppasswdd_xdr.c encodes. The server
 * protocol is the classic yppasswdd one; the field order below is what the
 * encoder in the pinned tree reads and writes.
 */

#ifndef _RPCSVC_YPPASSWD_H_
#define _RPCSVC_YPPASSWD_H_

typedef struct x_passwd {
    char *pw_name;
    char *pw_passwd;
    int pw_uid;
    int pw_gid;
    char *pw_gecos;
    char *pw_dir;
    char *pw_shell;
} x_passwd;

typedef struct yppasswd {
    char *oldpass;
    struct x_passwd newpw;
} yppasswd;

#endif /* _RPCSVC_YPPASSWD_H_ */
