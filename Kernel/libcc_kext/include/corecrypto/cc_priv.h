/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What libcorecrypto.dylib offers libSystem and nobody else: the fork hooks
 * libSystem's init.c calls. The kernel archive and the static archive do not
 * define them.
 */

#ifndef _CORECRYPTO_CC_PRIV_H_
#define _CORECRYPTO_CC_PRIV_H_

/* Keeps the generator still until the matching parent or child call. */
void cc_atfork_prepare(void);
void cc_atfork_parent(void);
/* Drops the state the child shares with its parent, so that the two never
 * draw the same bytes. */
void cc_atfork_child(void);

#endif /* _CORECRYPTO_CC_PRIV_H_ */
