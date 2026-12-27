/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <membershipPriv.h>: the private extensions of the membership API
 * that libsystem_info exports (Docs/spec/libsystem_info-exports.md).
 */

#ifndef _MEMBERSHIP_PRIV_H_
#define _MEMBERSHIP_PRIV_H_

#include <sys/cdefs.h>
#include <sys/types.h>
#include <uuid/uuid.h>

__BEGIN_DECLS

#define SID_TYPE_USER 0
#define SID_TYPE_GROUP 1

#define MBR_REC_TYPE_USER 1
#define MBR_REC_TYPE_GROUP 2

/* only supported by mbr_identifier_translate for target type */
#define ID_TYPE_UID_OR_GID 30
#define ID_TYPE_NAME 31
#define ID_TYPE_WINDOWS_FQN 32

int mbr_reset_cache(void);
int mbr_user_name_to_uuid(const char *, uuid_t);
int mbr_group_name_to_uuid(const char *, uuid_t);
int mbr_uuid_to_id_with_gid(const uuid_t, uid_t *, int *);
int mbr_check_membership_by_id(uuid_t, gid_t, int *);
int mbr_check_membership_refresh(const uuid_t, uuid_t, int *);
int mbr_identifier_translate(int, const void *, size_t, int, void **, int *);
int mbr_set_uid(const uuid_t, uid_t);
int mbr_set_gid(const uuid_t, gid_t);
int mbr_get_uid(const uuid_t, uid_t *);
int mbr_get_gid(const uuid_t, gid_t *);
int mbr_close_connections(void);

__END_DECLS

#endif /* _MEMBERSHIP_PRIV_H_ */
