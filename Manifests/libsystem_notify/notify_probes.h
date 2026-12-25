/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * The DTrace probe header notify_client.c includes. On builds without the
 * SystemConfiguration DTrace provider the probe predicates are constant 0, so
 * the probe call sites compile away.
 */
#ifndef _NOTIFY_PROBES_H_
#define _NOTIFY_PROBES_H_

#define NOTIFY_REGISTER_MACH_PORT_ENABLED() 0
#define NOTIFY_POST_ENABLED() 0
#define NOTIFY_CHECK_ENABLED() 0
#define NOTIFY_DELIVER_START_ENABLED() 0
#define NOTIFY_DELIVER_END_ENABLED() 0

#define NOTIFY_REGISTER_MACH_PORT(name, notify_port, flags, token) ((void)0)
#define NOTIFY_POST(name) ((void)0)
#define NOTIFY_CHECK(token, check) ((void)0)
#define NOTIFY_DELIVER_START(name) ((void)0)
#define NOTIFY_DELIVER_END(name) ((void)0)

#endif /* _NOTIFY_PROBES_H_ */
