/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <membershipPriv.h>: the private extensions of the membership API
 * (name lookup and group-membership by id) that Apple's libsystem_info uses
 * internally (Docs/spec/libsystem_c-headers.md).
 */

#ifndef _MEMBERSHIP_PRIV_H_
#define _MEMBERSHIP_PRIV_H_

#include <sys/cdefs.h>
#include <sys/types.h>
#include <uuid/uuid.h>

__BEGIN_DECLS

int mbr_user_name_to_uuid(const char *, uuid_t);
int mbr_group_name_to_uuid(const char *, uuid_t);
int mbr_uuid_to_id_with_gid(const uuid_t, uid_t *, int *);
int mbr_check_membership_by_id(uuid_t, gid_t, int *);
int mbr_set_uid(const uuid_t, uid_t);
int mbr_set_gid(const uuid_t, gid_t);
int mbr_get_uid(const uuid_t, uid_t *);
int mbr_get_gid(const uuid_t, gid_t *);

__END_DECLS

#endif /* _MEMBERSHIP_PRIV_H_ */
