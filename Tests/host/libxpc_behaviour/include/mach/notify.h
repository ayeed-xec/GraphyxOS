/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MACH_NOTIFY_H
#define MACH_NOTIFY_H

#include <mach/mach.h>

#define MACH_NOTIFY_PORT_DELETED 0101
#define MACH_NOTIFY_NO_SENDERS 0106
#define MACH_NOTIFY_SEND_ONCE 0107
#define MACH_NOTIFY_DEAD_NAME 0110

#pragma pack(push, 4)
typedef struct {
    mach_msg_header_t not_header;
    unsigned char NDR[8];
    mach_port_name_t not_port;
    uint32_t trailer[2];
} mach_dead_name_notification_t;

typedef struct {
    mach_msg_header_t not_header;
    unsigned char NDR[8];
    mach_msg_type_number_t not_count;
    uint32_t trailer[2];
} mach_no_senders_notification_t;
#pragma pack(pop)

#endif
