/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room forward of the libbsm header libdarwin's internal.h includes.
 * libbsm is not published in the vendored trees and no libdarwin source uses
 * its audit API (mach.c reads the kernel's mach_msg_audit_trailer_t only), so
 * this header contains no declarations.
 */

#ifndef __BSM_LIBBSM_H__
#define __BSM_LIBBSM_H__

#endif
