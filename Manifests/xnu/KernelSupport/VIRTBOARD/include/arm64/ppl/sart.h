/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SART (Apple's system address resolution table) bootstrap, as
 * osfmk/arm/pmap/pmap.c calls it from pmap_bootstrap(). Written from that
 * call site only. VIRTBOARD has no SART; see src/sart.c.
 */

#ifndef _ARM64_PPL_SART_H_
#define _ARM64_PPL_SART_H_

#include <sys/cdefs.h>

__BEGIN_DECLS
void sart_bootstrap(void);
__END_DECLS

#endif /* _ARM64_PPL_SART_H_ */
