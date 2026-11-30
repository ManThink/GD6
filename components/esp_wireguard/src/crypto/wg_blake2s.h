#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WG_BLAKE2S_BLOCK_LEN  64
#define WG_BLAKE2S_MAX_OUT    32

typedef struct {
    uint32_t h[8];
    uint32_t t[2];
    uint8_t  buf[WG_BLAKE2S_BLOCK_LEN];
    size_t   buflen;
    size_t   outlen;
} wg_blake2s_ctx_t;

void wg_blake2s_init(wg_blake2s_ctx_t *ctx, size_t outlen,
                     const uint8_t *key, size_t keylen);
void wg_blake2s_update(wg_blake2s_ctx_t *ctx, const uint8_t *in, size_t inlen);
void wg_blake2s_final(wg_blake2s_ctx_t *ctx, uint8_t *out);

void wg_blake2s(uint8_t *out, size_t outlen,
                const uint8_t *key, size_t keylen,
                const uint8_t *in, size_t inlen);

void wg_hmac_blake2s(uint8_t out[32],
                     const uint8_t *key, size_t keylen,
                     const uint8_t *data, size_t datalen);

void wg_kdf1(uint8_t t1[32],
             const uint8_t key[32],
             const uint8_t *input, size_t input_len);

void wg_kdf2(uint8_t t1[32], uint8_t t2[32],
             const uint8_t key[32],
             const uint8_t *input, size_t input_len);

void wg_kdf3(uint8_t t1[32], uint8_t t2[32], uint8_t t3[32],
             const uint8_t key[32],
             const uint8_t *input, size_t input_len);

#ifdef __cplusplus
}
#endif
