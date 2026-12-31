/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_BSM_AUDIT_H
#define MODEL_BSM_AUDIT_H

#include <mach/message.h>
#include <stdint.h>
#include <sys/types.h>

#define AU_IPv4 4
#define AU_ASSIGN_ASID (-1)

typedef pid_t au_asid_t;

struct auditinfo_addr {
    uid_t ai_auid;
    struct {
        unsigned int am_success;
        unsigned int am_failure;
    } ai_mask;
    struct {
        dev_t at_port;
        uint32_t at_type;
        uint32_t at_addr[4];
    } ai_termid;
    au_asid_t ai_asid;
    uint64_t ai_flags;
};

int getaudit_addr(struct auditinfo_addr *info, int length);
int setaudit_addr(const struct auditinfo_addr *info, int length);
int audit_session_port(au_asid_t session, mach_port_name_t *port);
au_asid_t audit_session_join(mach_port_name_t port);

#endif
