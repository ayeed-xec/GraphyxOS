/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HMAC_DRBG, NIST SP 800-90A Rev 1 section 10.1.2, over the HMAC of
 * <corecrypto/cchmac.h>. The three algorithms are the ones the standard names:
 * Instantiate seeds Key = 0x00.. and V = 0x01.. and runs one Update over
 * entropy || nonce || personalization; Generate produces blocks V =
 * HMAC(Key, V) and always runs a final Update with no provided data; Reseed
 * folds fresh entropy in through Update and resets the counter to 1.
 *
 * No allocation and no assertions: state lives in the caller's struct, and
 * every failure is a CCDRBG_STATUS_* return.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccdrbg.h>
#include <corecrypto/cchmac.h>

#include <corecrypto/ccmem.h>

#define CCDRBG_MAGIC ((uint64_t)0x4d4143484d524247ULL)

struct drbg_part {
    const unsigned char *ptr;
    size_t len;
};

/* HMAC(Key, part[0] || ... || part[count-1]) in one streaming pass. */
static void hmac_seq(const struct ccdigest_info *di, const unsigned char *key, size_t key_len,
                     const struct drbg_part *part, size_t count, unsigned char *out)
{
    cchmac_di_decl(di, ctx);

    cchmac_init(di, ctx, key_len, key);
    for (size_t i = 0; i < count; i++) {
        if (part[i].len != 0) {
            cchmac_update(di, ctx, part[i].len, part[i].ptr);
        }
    }
    cchmac_final(di, ctx, out);
}

/*
 * The same HMAC with the two states after the ipad and opad blocks kept, so a
 * caller that hashes many messages under one key pays for those two
 * compressions once instead of once per message.
 */
struct hmac_states {
    const struct ccdigest_info *di;
    ccdigest_ctx_t inner;
    ccdigest_ctx_t outer;
};

static void hmac_states_init(struct hmac_states *hs, size_t key_len, const unsigned char *key)
{
    const struct ccdigest_info *di = hs->di;
    unsigned char pad[CCK_MAX_BLOCK];
    size_t bs = di->block_size;

    memset(pad, 0, bs);
    if (key_len > bs) {
        ccdigest(di, key_len, key, pad);
    }
    else {
        memcpy(pad, key, key_len);
    }
    for (size_t i = 0; i < bs; i++) {
        pad[i] ^= 0x36;
    }
    ccdigest_init(di, hs->inner);
    ccdigest_update(di, hs->inner, bs, pad);
    for (size_t i = 0; i < bs; i++) {
        pad[i] ^= 0x36 ^ 0x5c;
    }
    ccdigest_init(di, hs->outer);
    ccdigest_update(di, hs->outer, bs, pad);
    cc_clear(sizeof(pad), pad);
}

static void hmac_states_hmac(struct hmac_states *hs, size_t len, const unsigned char *msg,
                             unsigned char *out)
{
    const struct ccdigest_info *di = hs->di;
    const size_t size = ccdigest_di_size(di);
    unsigned char inner[CCK_MAX_DIGEST_OUTPUT];
    ccdigest_di_decl(di, work);

    memcpy(work, hs->inner, size);
    ccdigest_update(di, work, len, msg);
    ccdigest_final(di, work, inner);
    memcpy(work, hs->outer, size);
    ccdigest_update(di, work, di->output_size, inner);
    ccdigest_final(di, work, out);
    cc_clear(sizeof(inner), inner);
}

/*
 * HMAC_DRBG_Update(provided_data, Key, V), SP 800-90A Rev 1 section 10.1.2.1.
 * `provided` is NULL for the empty update Generate ends with; otherwise its
 * three parts are concatenated as provided_data (either may be empty).
 */
static void drbg_update(struct ccdrbg_state *state, const struct drbg_part *provided)
{
    static const unsigned char zero = 0x00;
    static const unsigned char one = 0x01;
    struct drbg_part parts[5];
    size_t n = state->di->output_size;

    parts[0].ptr = state->v;
    parts[0].len = n;
    parts[1].ptr = &zero;
    parts[1].len = 1;
    if (provided != NULL) {
        parts[2] = provided[0];
        parts[3] = provided[1];
        parts[4] = provided[2];
    }
    hmac_seq(state->di, state->key, n, parts, provided != NULL ? 5 : 2, state->key);

    parts[0].ptr = state->v;
    parts[0].len = n;
    hmac_seq(state->di, state->key, n, parts, 1, state->v);

    if (provided != NULL) {
        parts[1].ptr = &one;
        parts[2] = provided[0];
        parts[3] = provided[1];
        parts[4] = provided[2];
        hmac_seq(state->di, state->key, n, parts, 5, state->key);
        hmac_seq(state->di, state->key, n, parts, 1, state->v);
    }
}

void ccdrbg_init_info(struct ccdrbg_info *info, const struct ccdigest_info *di)
{
    if (info != NULL) {
        info->size = sizeof(struct ccdrbg_state);
        info->di = di;
        info->custom = NULL;
    }
}

void ccdrbg_factory_nisthmac(struct ccdrbg_info *info, const struct ccdrbg_nisthmac_custom *custom)
{
    if (info == NULL) {
        return;
    }
    info->size = sizeof(struct ccdrbg_state);
    info->di = custom != NULL ? custom->di : NULL;
    info->custom = custom;
}

int ccdrbg_init(const struct ccdrbg_info *info, struct ccdrbg_state *state, size_t entropy_len,
                const void *entropy, size_t nonce_len, const void *nonce, size_t ps_len,
                const void *personalization)
{
    struct drbg_part parts[3];

    if (info == NULL || info->di == NULL || state == NULL || entropy == NULL) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (entropy_len < info->di->output_size) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if ((nonce_len != 0 && nonce == NULL) || (ps_len != 0 && personalization == NULL)) {
        return CCDRBG_STATUS_ERR_PARAM;
    }

    memset(state, 0, sizeof(*state));
    state->di = info->di;
    memset(state->key, 0x00, info->di->output_size);
    memset(state->v, 0x01, info->di->output_size);

    parts[0].ptr = entropy;
    parts[0].len = entropy_len;
    parts[1].ptr = nonce;
    parts[1].len = nonce_len;
    parts[2].ptr = personalization;
    parts[2].len = ps_len;
    drbg_update(state, parts);

    state->reseed_counter = 1;
    state->magic = CCDRBG_MAGIC;
    return CCDRBG_STATUS_OK;
}

int ccdrbg_generate(const struct ccdrbg_info *info, struct ccdrbg_state *state, size_t out_len,
                    void *out, size_t additional_len, const void *additional)
{
    struct drbg_part parts[3];
    unsigned char block[CCK_MAX_STATE];
    ccdigest_di_decl(info->di, istore);
    ccdigest_di_decl(info->di, ostore);
    struct hmac_states hs;
    size_t n;
    size_t done = 0;

    /* `info` is the factory's output and may be the same on every call; the
     * digest it named is already in the state, so a mismatched or NULL `info`
     * is caught here rather than by reading a stale field. */
    if (info == NULL || info->di == NULL) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (state == NULL || state->di != info->di || state->magic != CCDRBG_MAGIC) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (out_len != 0 && out == NULL) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (out_len > CCDRBG_MAX_REQUEST_BYTES) {
        return CCDRBG_STATUS_ERR_REQUEST;
    }
    if (additional_len != 0 && additional == NULL) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (state->reseed_counter > CCDRBG_MAX_RESEED_INTERVAL) {
        return CCDRBG_STATUS_NEED_RESEED;
    }

    parts[0].ptr = additional;
    parts[0].len = additional_len;
    parts[1].ptr = NULL;
    parts[1].len = 0;
    parts[2].ptr = NULL;
    parts[2].len = 0;
    if (additional_len != 0) {
        drbg_update(state, parts);
    }

    n = state->di->output_size;
    hs.di = state->di;
    hs.inner = istore;
    hs.outer = ostore;
    hmac_states_init(&hs, n, state->key);
    while (done < out_len) {
        size_t take = out_len - done;

        hmac_states_hmac(&hs, n, state->v, block);
        memcpy(state->v, block, n);
        if (take > n) {
            take = n;
        }
        memcpy((unsigned char *)out + done, state->v, take);
        done += take;
    }
    cc_clear(ccdigest_di_size(state->di), istore);
    cc_clear(ccdigest_di_size(state->di), ostore);

    /* Step 6 mixes the additional input in a second time, after the output. */
    drbg_update(state, additional_len != 0 ? parts : NULL);
    state->reseed_counter++;
    cc_clear(sizeof(block), block);
    return CCDRBG_STATUS_OK;
}

int ccdrbg_reseed(const struct ccdrbg_info *info, struct ccdrbg_state *state, size_t entropy_len,
                  const void *entropy, size_t additional_len, const void *additional)
{
    struct drbg_part parts[3];

    if (info == NULL || info->di == NULL) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (state == NULL || state->di != info->di || state->magic != CCDRBG_MAGIC) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (entropy == NULL || entropy_len < state->di->output_size) {
        return CCDRBG_STATUS_ERR_PARAM;
    }
    if (additional_len != 0 && additional == NULL) {
        return CCDRBG_STATUS_ERR_PARAM;
    }

    parts[0].ptr = entropy;
    parts[0].len = entropy_len;
    parts[1].ptr = additional;
    parts[1].len = additional_len;
    parts[2].ptr = NULL;
    parts[2].len = 0;
    drbg_update(state, parts);

    state->reseed_counter = 1;
    return CCDRBG_STATUS_OK;
}

void ccdrbg_uninstantiate(struct ccdrbg_state *state)
{
    if (state == NULL) {
        return;
    }
    cc_clear(sizeof(*state), state);
}
