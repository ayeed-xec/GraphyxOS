// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Signs a thin program again, ad hoc, with the entitlements given, in the XML form,
// the DER form or both. codesign(1) always writes both and makes them agree; what the
// kernel does with one form alone, or with two that differ, needs this (R269).
// Every hash of the result is right.

#ifndef PROBE_SIGN_H
#define PROBE_SIGN_H

#include <CommonCrypto/CommonDigest.h>
#include <mach-o/loader.h>
#include <stdlib.h>
#include <string.h>

/* osfmk/kern/cs_blobs.h */
#define MAGIC_SIGNATURE 0xfade0cc0u
#define MAGIC_DIRECTORY 0xfade0c02u
#define MAGIC_XML 0xfade7171u
#define MAGIC_DER 0xfade7172u
#define SLOT_XML 5u
#define SLOT_DER 7u
#define HASH CC_SHA256_DIGEST_LENGTH
#define BLOB_HEADER 8u

static uint32_t get(const unsigned char *at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static void put(unsigned char *at, uint32_t value)
{
    at[0] = (unsigned char)(value >> 24);
    at[1] = (unsigned char)(value >> 16);
    at[2] = (unsigned char)(value >> 8);
    at[3] = (unsigned char)value;
}

/* Writes one blob and its hash in the special slot. */
static size_t blob(unsigned char *to, uint32_t magic, const void *bytes, size_t length,
                   unsigned char *hash)
{
    put(to, magic);
    put(to + 4, (uint32_t)(length + BLOB_HEADER));
    memcpy(to + BLOB_HEADER, bytes, length);
    CC_SHA256(to, (CC_LONG)(length + BLOB_HEADER), hash);
    return length + BLOB_HEADER;
}

/* The load commands say how long the signature is; the first page holds them. */
static int set_length(unsigned char *file, size_t signature, size_t length)
{
    struct mach_header_64 *header = (void *)file;
    unsigned char *at = file + sizeof(*header);
    int found = 0;

    for (uint32_t i = 0; i < header->ncmds; i++) {
        struct load_command *command = (void *)at;

        if (command->cmd == LC_CODE_SIGNATURE) {
            ((struct linkedit_data_command *)(void *)at)->datasize = (uint32_t)length;
            found++;
        }
        else if (command->cmd == LC_SEGMENT_64) {
            struct segment_command_64 *segment = (void *)at;

            if (strcmp(segment->segname, SEG_LINKEDIT) == 0) {
                segment->filesize = signature + length - segment->fileoff;
                segment->vmsize = (segment->filesize + 0x3fff) & ~0x3fffULL;
                found++;
            }
        }
        at += command->cmdsize;
    }
    return found == 2;
}

static size_t signature_offset(const unsigned char *file)
{
    const struct mach_header_64 *header = (const void *)file;
    const unsigned char *at = file + sizeof(*header);

    for (uint32_t i = 0; i < header->ncmds; i++) {
        const struct load_command *command = (const void *)at;

        if (command->cmd == LC_CODE_SIGNATURE) {
            return ((const struct linkedit_data_command *)(const void *)at)->dataoff;
        }
        at += command->cmdsize;
    }
    return 0;
}

// xml is the document, der the bytes after the blob header, NULL for none. The caller
// frees the result; NULL when the file is not a thin signed program.
static unsigned char *resign(const unsigned char *file, size_t size, const char *xml,
                             const unsigned char *der, size_t der_length, size_t *new_size)
{
    const size_t xml_length = xml != NULL ? strlen(xml) : 0;
    const uint32_t blobs = 1 + (xml != NULL) + (der != NULL);
    const size_t index = 12 + blobs * 8;
    const size_t signature = signature_offset(file);
    const unsigned char *old = NULL;
    unsigned char *made, *super, *directory, *hashes;
    size_t head, page, pages, directory_length, length, at;
    uint32_t slot = 1;

    if (signature == 0 || signature + 12 > size || get(file + signature) != MAGIC_SIGNATURE) {
        return NULL;
    }
    for (uint32_t i = 0; i < get(file + signature + 8); i++) {
        if (get(file + signature + 12 + i * 8) == 0) {
            old = file + signature + get(file + signature + 16 + i * 8);
        }
    }
    if (old == NULL || get(old) != MAGIC_DIRECTORY || get(old + 32) != signature) {
        return NULL;
    }
    /* Up to the special slots: the fields and the identifier. */
    head = get(old + 16) - get(old + 24) * HASH;
    page = (size_t)1 << old[39];
    pages = (signature + page - 1) / page;
    directory_length = head + (SLOT_DER + pages) * HASH;
    length = index + directory_length + (xml != NULL ? xml_length + BLOB_HEADER : 0) +
             (der != NULL ? der_length + BLOB_HEADER : 0);
    made = calloc(1, signature + length);
    if (made == NULL) {
        return NULL;
    }
    memcpy(made, file, signature);
    if (!set_length(made, signature, length)) {
        free(made);
        return NULL;
    }
    super = made + signature;
    directory = super + index;
    put(super, MAGIC_SIGNATURE);
    put(super + 4, (uint32_t)length);
    put(super + 8, blobs);
    put(super + 16, (uint32_t)index);

    memcpy(directory, old, head);
    hashes = directory + head + SLOT_DER * HASH;
    put(directory + 4, (uint32_t)directory_length);
    put(directory + 16, (uint32_t)(hashes - directory));
    put(directory + 24, SLOT_DER);
    at = index + directory_length;
    if (xml != NULL) {
        put(super + 12 + slot * 8, SLOT_XML);
        put(super + 16 + slot++ * 8, (uint32_t)at);
        at += blob(super + at, MAGIC_XML, xml, xml_length, hashes - SLOT_XML * HASH);
    }
    if (der != NULL) {
        put(super + 12 + slot * 8, SLOT_DER);
        put(super + 16 + slot * 8, (uint32_t)at);
        blob(super + at, MAGIC_DER, der, der_length, hashes - SLOT_DER * HASH);
    }
    for (size_t i = 0; i < pages; i++) {
        size_t from = i * page;

        CC_SHA256(made + from, (CC_LONG)(signature - from < page ? signature - from : page),
                  hashes + i * HASH);
    }
    *new_size = signature + length;
    return made;
}

// The DER form of { key: value }, a boolean; its length, 0 if it does not fit.
static size_t der_boolean(unsigned char *out, size_t size, const char *key, int value)
{
    const size_t length = strlen(key);
    const size_t pair = length + 5;
    unsigned char *at = out;

    /* Every length is one byte. */
    if (pair + 9 > size || pair + 7 > 127) {
        return 0;
    }
    *at++ = 0x70;
    *at++ = (unsigned char)(pair + 7);
    memcpy(at, "\x02\x01\x01", 3);
    at += 3;
    *at++ = 0xb0;
    *at++ = (unsigned char)(pair + 2);
    *at++ = 0x30;
    *at++ = (unsigned char)pair;
    *at++ = 0x0c;
    *at++ = (unsigned char)length;
    memcpy(at, key, length);
    at += length;
    *at++ = 0x01;
    *at++ = 0x01;
    *at++ = value ? 0xff : 0x00;
    return (size_t)(at - out);
}

#endif
