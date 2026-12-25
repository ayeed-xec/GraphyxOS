/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <cckyber.h>, the name Apple's headers give their Kyber KEM. It is an
 * alias over cckem: the infos are the same ML-KEM parameter sets, and the
 * wire format is FIPS 203's.
 */

#ifndef _CORECRYPTO_CCKYBER_H_
#define _CORECRYPTO_CCKYBER_H_

#include <corecrypto/cckem.h>

/* ML-KEM-768 and ML-KEM-1024 under their Kyber wire names. */
#define cckyber768_info cckem_kyber768_info
#define cckyber1024_info cckem_kyber1024_info

#endif /* _CORECRYPTO_CCKYBER_H_ */
