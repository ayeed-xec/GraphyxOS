/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <membership.h>: the user and group membership lookup API as
 * documented on macOS. The functions are exported by libsystem_info
 * (Docs/spec/libsystem_c-headers.md, Docs/spec/libsystem_info-exports.md).
 */

#ifndef _MEMBERSHIP_H_
#define _MEMBERSHIP_H_

#include <sys/cdefs.h>
#include <sys/types.h>
#include <uuid/uuid.h>

__BEGIN_DECLS

#define ID_TYPE_UID 0
#define ID_TYPE_GID 1
#define ID_TYPE_SID 3
#define ID_TYPE_USERNAME 4
#define ID_TYPE_GROUPNAME 5
#define ID_TYPE_UUID 6
#define ID_TYPE_GROUP_NFS 7
#define ID_TYPE_USER_NFS 8
#define ID_TYPE_GSS_EXPORT_NAME 10
#define ID_TYPE_X509_DN 11
#define ID_TYPE_KERBEROS 12
#define ID_TYPE_MAX 13

int mbr_uid_to_uuid(uid_t, uuid_t);
int mbr_gid_to_uuid(gid_t, uuid_t);
int mbr_identifier_to_uuid(int, const void *, size_t, uuid_t);
int mbr_uuid_to_id(const uuid_t, id_t *, int *);
int mbr_check_membership(const uuid_t, const uuid_t, int *);
int mbr_check_service_membership(const uuid_t, const char *, int *);

__END_DECLS

#endif /* _MEMBERSHIP_H_ */
