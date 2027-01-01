/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The published sources come without this header. These are the types that
   its users show. */
#pragma once

#include <CoreFoundation/CFBase.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    size_t Length;
    uint8_t *Data;
} SecAsn1Item, SecAsn1Oid;
typedef struct {
    SecAsn1Oid algorithm;
    SecAsn1Item parameters;
} SecAsn1AlgId;
typedef struct {
    SecAsn1AlgId algorithm;
    SecAsn1Item subjectPublicKey;
} SecAsn1PubKeyInfo;
typedef struct SecAsn1Template_struct SecAsn1Template;
typedef const SecAsn1Template *SecAsn1TemplateChooser(void *arg, Boolean enc, const char *buf,
                                                      void *dest);
typedef SecAsn1TemplateChooser *SecAsn1TemplateChooserPtr;
#define SEC_ASN1_API_DEPRECATED
