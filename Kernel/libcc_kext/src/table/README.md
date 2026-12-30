<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# g_crypto_funcs inventory (M8, first half)

`register_crypto.h` defines `struct crypto_functions_t` with **56 fields**.
This table maps each field to what `Kernel/libcc_kext` provides. "This change"
marks an accessor added in `src/table/modes_compat.c`, declared in
`include/corecrypto/ccmode_compat.h` (no frozen header was edited).

`g_crypto_funcs.c` was **not written** in the first pass, when 21 fields were
still NULL and the design forbids a table with holes. Two later lanes closed
those 21 — see "Fields that were missing and are now bridged" below — so every
field now has a provider and the table file is unblocked. It is still not
written here because `register_crypto.h` cannot be compiled on the Linux host;
the file must be added and checked by a kernel-mode build.

## Fields that are filled (35)

| Group | Fields | Provided by |
|---|---|---|
| digest | ccdigest_init, ccdigest_update, ccdigest_final, ccdigest | `ccdigest.h` / `src/digest/ccdigest.c` |
| digest info | ccmd5_di, ccsha1_di, ccsha256_di, ccsha384_di, ccsha512_di | `ccmd5.h`, `ccsha.h`, `ccsha3.h` |
| hmac | cchmac_init, cchmac_update, cchmac_final, cchmac | `cchmac.h` / `src/mac/hmac.c` |
| AES | ccaes_ecb_encrypt, ccaes_ecb_decrypt, ccaes_cbc_encrypt, ccaes_cbc_decrypt, ccaes_ctr, ccaes_xts_encrypt, ccaes_xts_decrypt, ccaes_gcm_encrypt, ccaes_gcm_decrypt | `ccaes.h`, `ccxts.h`, `ccgcm.h` mode accessors (`_mode()`) |
| GCM helpers | ccgcm_init_with_iv, ccgcm_inc_iv | **this change**: `ccgcm_init_with_iv`, `ccgcm_inc_iv` |
| DES | ccdes_ecb_encrypt, ccdes_ecb_decrypt, ccdes_cbc_encrypt, ccdes_cbc_decrypt | **this change**: `ccdes_*_mode()` over `ccdes.c` |
| DES key | ccdes_key_is_weak, ccdes_key_set_odd_parity | `ccdes.h` |
| 3DES | cctdes_ecb_encrypt, cctdes_ecb_decrypt, cctdes_cbc_encrypt, cctdes_cbc_decrypt | **this change**: `cctdes_*_mode()` over `ccdes.c` |
| RSA | ccrsa_verify_pkcs1v15 | `ccrsa.h` / `src/rsa/rsa.c` |

(25 of these existed before this change; 10 are the DES/3DES mode accessors
and the two GCM helpers added here.)

## Fields that were missing and are now bridged (21)

| Field | Now provided by |
|---|---|
| ccchacha20poly1305_fns | `src/table/chacha_fns.c` (ten-member vtable over `ccmode_chacha20poly1305`; `info()` is zeroed and documented, since our mode has no `info`) |
| ccpad_cts3_encrypt, ccpad_cts3_decrypt | `src/modes/pad_cts3.c`, six-argument shape; carries forward C_{n-1} |
| ccrng_fn | `src/table/random.c`, `struct ccrng_state *(*)(int *error)` over the kernel PRNG once it runs, else the seeded DRBG |
| ccrsa_make_pub | `src/table/rsa_make_pub.c`, SPKI or raw exp/mod, OID and 4096-bit checks |
| random_generate, random_uniform, random_kmem_ctx_size, random_kmem_init | `src/table/random.c` over `ccdrbg_hmac` + `ccrng_state` |
| crypto_digest_ctx_size, crypto_digest_init, crypto_digest_update, crypto_digest_final, crypto_digest | `src/table/cryptodispatch.c` over `crypto_digest_alg_t` |
| crypto_hmac_ctx_size, crypto_hmac_di_size, crypto_hmac_init, crypto_hmac_update, crypto_hmac_final, crypto_hmac_oneshot, crypto_hmac_verify | `src/table/cryptodispatch.c` over `cchmac`, constant-time verify |

The tests for these live in `Tests/host/libcc_kext_dispatch` (119 checks) and
`Tests/host/libcc_kext_table2` (133 checks). Neither compiles
`register_crypto.h`: the struct shapes there are a verbatim excerpt of the
five-field subset each test needs, and the real proof is the kernel link.

## Notes

- GCM context is caller-owned; `ccgcm_init_with_iv` is `setkey` + 96-bit
  `set_iv`, and begins a sequence of IVs. `ccgcm_inc_iv` starts a message under
  the next one: it adds one to the last 8 bytes, keeps the first 4, and writes
  12 bytes to the caller. The sequence outlives `reset` and `finalize`, and an
  IV is never handed out twice under one key (SP 800-38D 8.2.1, RFC 4106).
- DES/3DES `cbc` modes take the IV buffer the caller supplies; our
  `ccmode_cbc` declares it `const void *`, so the shim casts it back to the
  `void *` that `ccdes_cbc_*` (correctly) advances.
- Test: `Tests/host/libcc_kext_table` asserts the 8 accessors are non-NULL,
  pairwise distinct, correctly sized, and agree with `ccdes.c`; it also drives
  both GCM helpers. `Tests/host/libcc_kext_esp_gcm` drives them through xnu's
  own `corecrypto_aes.c` in the order IPsec does.
- The table itself is `src/table/g_crypto_funcs.c`, behind
  `cckeckext_crypto_functions()` in `<corecrypto/cckext.h>`: XNU keeps the
  symbol and fills it with `register_crypto_functions()`, so the provider hands
  the table over rather than defining it. `register_crypto.h` does compile on
  the host once this library's include directory precedes the vendored
  corecrypto one, and `Tests/host/libcc_kext_registry` compiles the provider
  against it: all 56 fields non-NULL, the size asserted, and SHA-256 driven
  through the one-shot, the split and the dispatch entry points.
- The kernel build points the SHA-1, DES odd-parity and AES-CBC slots at the
  internal `cckeckext_*` implementations so xnu's own strong definitions own
  the public names; non-kernel builds export those public accessors as thin
  wrappers around the same implementations.
