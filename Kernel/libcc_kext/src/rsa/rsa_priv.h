/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the files of this directory share. */

#ifndef LIBCC_KEXT_RSA_PRIV_H
#define LIBCC_KEXT_RSA_PRIV_H

#include "../ccn/ccn_priv.h"

#include <corecrypto/ccrsa_priv.h>

/* Fills in a key whose ccrsa_ctx_n() is the room it has. */
int ccrsa_set_pub(ccrsa_pub_ctx_t pubk, cc_size nm, const cc_unit *m, cc_size ne, const cc_unit *e);

/*
 * The same for a private key: p and q in h limbs each, in either order. d, when
 * it is given, has to undo e, and m to be their product; without d it is
 * e^-1 mod lcm(p - 1, q - 1). A key that is refused leaves the context empty.
 */
int ccrsa_set_priv(ccrsa_full_ctx_t fk, cc_size h, const cc_unit *p, const cc_unit *q, cc_size ne,
                   const cc_unit *e, cc_size nd, const cc_unit *d, cc_size nm, const cc_unit *m);

#endif /* LIBCC_KEXT_RSA_PRIV_H */
