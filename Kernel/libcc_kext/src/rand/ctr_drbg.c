/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CTR_DRBG, NIST SP 800-90A Rev 1 section 10.2.1, over the AES block cipher
 * of <corecrypto/ccaes.h>. The derivation function is section 10.3.2, so
 * Instantiate and Reseed may take an entropy string of any length and
 * Generate may take additional input of any length.
 *
 * No allocation and no assertions: the state lives in the caller's struct
 * and every failure is -1.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccctrdrbg.h>

#include <corecrypto/cc.h>

#include <corecrypto/ccmem.h>

#define CCCTRDRBG_MAGIC ((uint64_t)0x4354524452424731ULL)

struct ccctrdrbg_part {
    const unsigned char *ptr;
    size_t len;
};

/*
 * BCC(K, IV || S), SP 800-90A section 10.3.3, streamed so that S never has to
 * be materialised. `x` is the chain value; a partial block is accumulated a
 * byte at a time and encrypted when full.
 */
struct ccctrdrbg_bcc {
    struct ccaes_key key;
    unsigned char x[CCCTRDRBG_BLOCK_SIZE];
    size_t used;
};

static void bcc_init(struct ccctrdrbg_bcc *bcc, const unsigned char *key, size_t key_size)
{
    ccaes_expand_key(&bcc->key, key_size, key);
    memset(bcc->x, 0, sizeof(bcc->x));
    bcc->used = 0;
}

static void bcc_add(struct ccctrdrbg_bcc *bcc, const unsigned char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        bcc->x[bcc->used] ^= data[i];
        bcc->used++;
        if (bcc->used == CCCTRDRBG_BLOCK_SIZE) {
            ccaes_encrypt_block(&bcc->key, bcc->x, bcc->x);
            bcc->used = 0;
        }
    }
}

/*
 * Block_Cipher_df (SP 800-90A section 10.3.2), writing exactly
 * key_size + block size bytes to `out`.
 */
static int block_cipher_df(size_t key_size, const struct ccctrdrbg_part *part, size_t count,
                           unsigned char *out)
{
    unsigned char header[8];
    unsigned char df_key[CCCTRDRBG_MAX_KEY_SIZE];
    unsigned char temp[CCCTRDRBG_MAX_SEED_SIZE] = {0};
    unsigned char iv[CCCTRDRBG_BLOCK_SIZE];
    unsigned char marker = 0x80;
    static const unsigned char zeros[CCCTRDRBG_BLOCK_SIZE] = {0};
    size_t seedlen = key_size + CCCTRDRBG_BLOCK_SIZE;
    size_t total = 0;
    size_t have = 0;
    size_t pad;
    uint32_t index = 0;

    if (key_size != CCCTRDRBG_AES128_KEY_SIZE && key_size != CCCTRDRBG_AES256_KEY_SIZE) {
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        if (part[i].len > (size_t)0xffffffffu - total) {
            return -1;
        }
        total += part[i].len;
    }

    header[0] = (unsigned char)(total >> 24);
    header[1] = (unsigned char)(total >> 16);
    header[2] = (unsigned char)(total >> 8);
    header[3] = (unsigned char)total;
    header[4] = (unsigned char)(seedlen >> 24);
    header[5] = (unsigned char)(seedlen >> 16);
    header[6] = (unsigned char)(seedlen >> 8);
    header[7] = (unsigned char)seedlen;

    for (size_t i = 0; i < key_size; i++) {
        df_key[i] = (unsigned char)i;
    }

    pad = (CCCTRDRBG_BLOCK_SIZE - ((sizeof(header) + total + 1) % CCCTRDRBG_BLOCK_SIZE)) %
          CCCTRDRBG_BLOCK_SIZE;

    while (have < seedlen) {
        struct ccctrdrbg_bcc bcc;

        memset(iv, 0, sizeof(iv));
        iv[0] = (unsigned char)(index >> 24);
        iv[1] = (unsigned char)(index >> 16);
        iv[2] = (unsigned char)(index >> 8);
        iv[3] = (unsigned char)index;

        bcc_init(&bcc, df_key, key_size);
        bcc_add(&bcc, iv, sizeof(iv));
        bcc_add(&bcc, header, sizeof(header));
        for (size_t i = 0; i < count; i++) {
            bcc_add(&bcc, part[i].ptr, part[i].len);
        }
        bcc_add(&bcc, &marker, 1);
        bcc_add(&bcc, zeros, pad);

        memcpy(temp + have, bcc.x, CCCTRDRBG_BLOCK_SIZE);
        have += CCCTRDRBG_BLOCK_SIZE;
        index++;
        cc_clear(sizeof(bcc), &bcc);
    }

    {
        size_t copy = key_size > sizeof(df_key) ? sizeof(df_key) : key_size;

        memcpy(df_key, temp, copy);
    }

    {
        struct ccaes_key schedule;
        unsigned char x[CCCTRDRBG_BLOCK_SIZE];
        size_t done = 0;

        memcpy(x, temp + key_size, CCCTRDRBG_BLOCK_SIZE);
        ccaes_expand_key(&schedule, key_size, df_key);
        while (done < seedlen) {
            ccaes_encrypt_block(&schedule, x, x);
            memcpy(out + done, x, CCCTRDRBG_BLOCK_SIZE);
            done += CCCTRDRBG_BLOCK_SIZE;
        }
        cc_clear(sizeof(schedule), &schedule);
        cc_clear(sizeof(x), x);
    }

    cc_clear(sizeof(df_key), df_key);
    cc_clear(sizeof(temp), temp);
    return 0;
}

static void increment_v(unsigned char *v)
{
    for (size_t i = CCCTRDRBG_BLOCK_SIZE; i > 0; i--) {
        v[i - 1]++;
        if (v[i - 1] != 0) {
            break;
        }
    }
}

/*
 * Blocks produced per whole-run AES-CTR call. The kernel rewrites `out` in
 * place, so the batch size costs stack only through the backend's own live
 * set; 32 blocks amortise the round-key loads over 512 bytes of keystream.
 */
#define CCCTRDRBG_BATCH_BLOCKS ((size_t)32)

static uint32_t v_low32(const unsigned char *v)
{
    return ((uint32_t)v[12] << 24) | ((uint32_t)v[13] << 16) | ((uint32_t)v[14] << 8) | v[15];
}

/* The CTR kernel advances the big-endian low 32-bit field, so it stands in for
 * the 128-bit increment only while that field cannot carry out of the run. */
static int ctr_batch_fits(const unsigned char *v, size_t nblocks)
{
    return (uint64_t)v_low32(v) + (uint64_t)nblocks < 0xffffffffULL;
}

/* The modes' counter holds the next block to use, SP 800-90A's V holds the
 * last block used, so a whole-run kernel leaves V one too far and the borrow
 * here puts it back. The batch path never carries out of the low field. */
static void decrement_v(unsigned char *v)
{
    for (size_t i = CCCTRDRBG_BLOCK_SIZE; i > 0; i--) {
        v[i - 1]--;
        if (v[i - 1] != 0xff) {
            break;
        }
    }
}

/* The kernel XORs its input, so keystream comes from a zero source: one static
 * page read instead of a store pass over the caller's buffer. */
static const unsigned char zero_source[CCCTRDRBG_BATCH_BLOCKS * CCCTRDRBG_BLOCK_SIZE];

/*
 * The next `nblocks` blocks of keystream: SP 800-90A's V = V + 1, then
 * block = AES(V), repeated, with `v` coming back advanced by `nblocks`. A run
 * of eight blocks or more goes to the AES-CTR kernel when the backend has one
 * and the counter cannot carry; below that the block-at-a-time loop is both the
 * oracle and the faster shape.
 */
static void drbg_keystream(struct ccaes_key *schedule, unsigned char *v, size_t nblocks,
                           unsigned char *out)
{
    const struct ccaes_impl *impl = ccaes_impl();

    if (nblocks >= 8 && impl != NULL && impl->ctr_blocks != NULL && ctr_batch_fits(v, nblocks)) {
        unsigned char ctr[CCCTRDRBG_BLOCK_SIZE];
        size_t done = 0;

        /* The kernel advances the counter it is handed, so a working copy walks
         * the whole run with no add/subtract between chunks; SP 800-90A's V is
         * last-used, one behind the kernel's next-to-use, hence the single
         * step at each end. */
        memcpy(ctr, v, sizeof(ctr));
        increment_v(ctr);
        while (done < nblocks) {
            size_t n = nblocks - done;

            if (n > CCCTRDRBG_BATCH_BLOCKS) {
                n = CCCTRDRBG_BATCH_BLOCKS;
            }
            impl->ctr_blocks(schedule, ctr, n, zero_source, out + done * CCCTRDRBG_BLOCK_SIZE);
            done += n;
        }
        decrement_v(ctr);
        memcpy(v, ctr, sizeof(ctr));
        return;
    }
    for (size_t done = 0; done < nblocks; done++) {
        increment_v(v);
        ccaes_encrypt_block(schedule, v, out + done * CCCTRDRBG_BLOCK_SIZE);
    }
}

/*
 * CTR_DRBG_Update (SP 800-90A section 10.2.1.2). `provided` is either
 * key_size + block size bytes or NULL for the update with no provided data.
 * The schedule covers the key the update starts from, so a generate call that
 * already built one hands it in instead of paying for a second expansion.
 */
static void ctrdrbg_update(struct ccctrdrbg_state *state, struct ccaes_key *schedule,
                           const unsigned char *provided)
{
    unsigned char temp[CCCTRDRBG_MAX_SEED_SIZE];
    size_t key_size = state->key_size;
    size_t seedlen = key_size + CCCTRDRBG_BLOCK_SIZE;

    drbg_keystream(schedule, state->v, seedlen / CCCTRDRBG_BLOCK_SIZE, temp);

    if (provided != NULL) {
        for (size_t i = 0; i < seedlen; i++) {
            temp[i] ^= provided[i];
        }
    }

    memcpy(state->key, temp, key_size);
    memcpy(state->v, temp + seedlen - CCCTRDRBG_BLOCK_SIZE, CCCTRDRBG_BLOCK_SIZE);
    cc_clear(sizeof(temp), temp);
}

/* The update with the schedule built from the state's current key. */
static void ctrdrbg_update_own(struct ccctrdrbg_state *state, const unsigned char *provided)
{
    struct ccaes_key schedule;

    ccaes_expand_key(&schedule, state->key_size, state->key);
    ctrdrbg_update(state, &schedule, provided);
    cc_clear(sizeof(schedule), &schedule);
}

static int key_size_valid(size_t key_size)
{
    return key_size == CCCTRDRBG_AES128_KEY_SIZE || key_size == CCCTRDRBG_AES256_KEY_SIZE;
}

static int df_seed_material(size_t key_size, const struct ccctrdrbg_part *part, size_t count,
                            unsigned char *out)
{
    return block_cipher_df(key_size, part, count, out);
}

static int reseed_internal(struct ccctrdrbg_state *state, const unsigned char *entropy,
                           size_t entropy_len, const unsigned char *additional,
                           size_t additional_len)
{
    struct ccctrdrbg_part parts[2];
    unsigned char material[CCCTRDRBG_MAX_SEED_SIZE];
    size_t count = 0;

    parts[count].ptr = entropy;
    parts[count].len = entropy_len;
    count++;
    if (additional_len != 0) {
        parts[count].ptr = additional;
        parts[count].len = additional_len;
        count++;
    }

    if (df_seed_material(state->key_size, parts, count, material) != 0) {
        return -1;
    }
    ctrdrbg_update_own(state, material);
    cc_clear(sizeof(material), material);
    state->reseed_counter = 1;
    return 0;
}

void ccctrdrbg_init_info(struct ccctrdrbg_info *info, size_t key_size)
{
    if (info == NULL) {
        return;
    }
    memset(info, 0, sizeof(*info));
    info->size = sizeof(struct ccctrdrbg_state);
    info->key_size = key_size;
    info->max_request_bytes = CCCTRDRBG_MAX_REQUEST_BYTES;
}

void ccctrdrbg_set_entropy_source(struct ccctrdrbg_info *info,
                                  int (*get_entropy)(void *ctx, size_t len, void *out), void *ctx)
{
    if (info == NULL) {
        return;
    }
    info->get_entropy = get_entropy;
    info->entropy_ctx = ctx;
}

int ccctrdrbg_init(const struct ccctrdrbg_info *info, struct ccctrdrbg_state *state,
                   size_t entropy_len, const void *entropy, size_t nonce_len, const void *nonce,
                   size_t ps_len, const void *personalization)
{
    struct ccctrdrbg_part parts[3];
    unsigned char material[CCCTRDRBG_MAX_SEED_SIZE];

    if (info == NULL || state == NULL || entropy == NULL) {
        return -1;
    }
    if (!key_size_valid(info->key_size)) {
        return -1;
    }
    if (entropy_len < info->key_size) {
        return -1;
    }
    if ((nonce_len != 0 && nonce == NULL) || (ps_len != 0 && personalization == NULL)) {
        return -1;
    }

    memset(state, 0, sizeof(*state));
    state->key_size = info->key_size;
    state->prediction_resistance = info->get_entropy != NULL;
    state->get_entropy = info->get_entropy;
    state->entropy_ctx = info->entropy_ctx;

    parts[0].ptr = entropy;
    parts[0].len = entropy_len;
    parts[1].ptr = nonce;
    parts[1].len = nonce_len;
    parts[2].ptr = personalization;
    parts[2].len = ps_len;

    if (df_seed_material(state->key_size, parts, 3, material) != 0) {
        cc_clear(sizeof(*state), state);
        return -1;
    }
    ctrdrbg_update_own(state, material);
    cc_clear(sizeof(material), material);

    state->reseed_counter = 1;
    state->magic = CCCTRDRBG_MAGIC;
    return 0;
}

int ccctrdrbg_reseed(const struct ccctrdrbg_info *info, struct ccctrdrbg_state *state,
                     size_t entropy_len, const void *entropy, size_t additional_len,
                     const void *additional)
{
    if (info == NULL || state == NULL || entropy == NULL) {
        return -1;
    }
    if (state->magic != CCCTRDRBG_MAGIC || !key_size_valid(state->key_size)) {
        return -1;
    }
    if (info->key_size != state->key_size) {
        return -1;
    }
    if (entropy_len < state->key_size) {
        return -1;
    }
    if (additional_len != 0 && additional == NULL) {
        return -1;
    }

    return reseed_internal(state, entropy, entropy_len, additional, additional_len);
}

int ccctrdrbg_generate(const struct ccctrdrbg_info *info, struct ccctrdrbg_state *state,
                       size_t out_len, void *out, size_t additional_len, const void *additional)
{
    unsigned char material[CCCTRDRBG_MAX_SEED_SIZE];
    const unsigned char *provided = NULL;
    struct ccaes_key schedule;
    size_t key_size;

    if (info == NULL || state == NULL) {
        return -1;
    }
    if (state->magic != CCCTRDRBG_MAGIC || !key_size_valid(state->key_size)) {
        return -1;
    }
    if (info->key_size != state->key_size) {
        return -1;
    }
    if (out_len != 0 && out == NULL) {
        return -1;
    }
    if (out_len > info->max_request_bytes) {
        return -1;
    }
    if (additional_len != 0 && additional == NULL) {
        return -1;
    }
    if (state->reseed_counter > CCCTRDRBG_MAX_RESEED_INTERVAL) {
        return -1;
    }

    if (state->prediction_resistance) {
        unsigned char entropy[CCCTRDRBG_MAX_SEED_SIZE];
        size_t entropy_len = state->key_size + CCCTRDRBG_BLOCK_SIZE;

        if (state->get_entropy == NULL ||
            state->get_entropy(state->entropy_ctx, entropy_len, entropy) != 0) {
            cc_clear(sizeof(entropy), entropy);
            return -1;
        }
        if (reseed_internal(state, entropy, entropy_len, additional, additional_len) != 0) {
            cc_clear(sizeof(entropy), entropy);
            return -1;
        }
        cc_clear(sizeof(entropy), entropy);
        /*
         * The reseed consumed the additional input, so the generate below
         * runs with no additional input (SP 800-90A section 9.3.1 step 7.4).
         */
    }
    else if (additional_len != 0) {
        struct ccctrdrbg_part part;

        part.ptr = additional;
        part.len = additional_len;
        if (df_seed_material(state->key_size, &part, 1, material) != 0) {
            return -1;
        }
        ctrdrbg_update_own(state, material);
        provided = material;
    }

    key_size = state->key_size;
    ccaes_expand_key(&schedule, key_size, state->key);
    /* The whole blocks go to the keystream in one run — one V step in, one out,
     * nothing between chunks — and only a partial tail pays for a block copy. */
    {
        size_t blocks = out_len / CCCTRDRBG_BLOCK_SIZE;
        size_t tail = out_len % CCCTRDRBG_BLOCK_SIZE;

        if (blocks != 0) {
            drbg_keystream(&schedule, state->v, blocks, (unsigned char *)out);
        }
        if (tail != 0) {
            unsigned char block[CCCTRDRBG_BLOCK_SIZE];

            drbg_keystream(&schedule, state->v, 1, block);
            memcpy((unsigned char *)out + blocks * CCCTRDRBG_BLOCK_SIZE, block, tail);
            cc_clear(sizeof(block), block);
        }
    }
    ctrdrbg_update(state, &schedule, provided);
    cc_clear(sizeof(schedule), &schedule);
    cc_clear(sizeof(material), material);
    state->reseed_counter++;
    return 0;
}

void ccctrdrbg_uninstantiate(struct ccctrdrbg_state *state)
{
    if (state != NULL) {
        cc_clear(sizeof(*state), state);
    }
}
