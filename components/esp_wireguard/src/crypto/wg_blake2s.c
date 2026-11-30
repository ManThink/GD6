#include "wg_blake2s.h"
#include "wg_crypto_util.h"

#include <string.h>

/* RFC 7693 Section 2.6: BLAKE2s initialization vector */
static const uint32_t k_iv[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
};

/* RFC 7693 Section 2.7: SIGMA message schedule permutation */
static const uint8_t k_sigma[10][16] = {
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
    { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
    { 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4 },
    {  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8 },
    {  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13 },
    {  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9 },
    { 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11 },
    { 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10 },
    {  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5 },
    { 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0 },
};

static inline void mix_g(uint32_t v[16], int a, int b, int c, int d, uint32_t x, uint32_t y)
{
    v[a] = v[a] + v[b] + x;
    v[d] = wg_rotr32(v[d] ^ v[a], 16);
    v[c] = v[c] + v[d];
    v[b] = wg_rotr32(v[b] ^ v[c], 12);
    v[a] = v[a] + v[b] + y;
    v[d] = wg_rotr32(v[d] ^ v[a], 8);
    v[c] = v[c] + v[d];
    v[b] = wg_rotr32(v[b] ^ v[c], 7);
}

static void compress_block(wg_blake2s_ctx_t *ctx, const uint8_t block[64], bool is_last)
{
    uint32_t m[16];
    uint32_t v[16];

    for (int i = 0; i < 16; i++) {
        m[i] = wg_load_le32(block + i * 4);
    }
    for (int i = 0; i < 8; i++) {
        v[i] = ctx->h[i];
        v[i + 8] = k_iv[i];
    }
    v[12] ^= ctx->t[0];
    v[13] ^= ctx->t[1];
    if (is_last) {
        v[14] = ~v[14];
    }

    for (int r = 0; r < 10; r++) {
        const uint8_t *s = k_sigma[r];
        mix_g(v, 0, 4,  8, 12, m[s[0]],  m[s[1]]);
        mix_g(v, 1, 5,  9, 13, m[s[2]],  m[s[3]]);
        mix_g(v, 2, 6, 10, 14, m[s[4]],  m[s[5]]);
        mix_g(v, 3, 7, 11, 15, m[s[6]],  m[s[7]]);
        mix_g(v, 0, 5, 10, 15, m[s[8]],  m[s[9]]);
        mix_g(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        mix_g(v, 2, 7,  8, 13, m[s[12]], m[s[13]]);
        mix_g(v, 3, 4,  9, 14, m[s[14]], m[s[15]]);
    }

    for (int i = 0; i < 8; i++) {
        ctx->h[i] ^= v[i] ^ v[i + 8];
    }
    wg_memzero(m, sizeof(m));
    wg_memzero(v, sizeof(v));
}

static void add_counter(wg_blake2s_ctx_t *ctx, uint32_t inc)
{
    ctx->t[0] += inc;
    if (ctx->t[0] < inc) {
        ctx->t[1]++;
    }
}

void wg_blake2s_init(wg_blake2s_ctx_t *ctx, size_t outlen,
                     const uint8_t *key, size_t keylen)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->outlen = (outlen > 0 && outlen <= WG_BLAKE2S_MAX_OUT) ? outlen : WG_BLAKE2S_MAX_OUT;
    for (int i = 0; i < 8; i++) {
        ctx->h[i] = k_iv[i];
    }
    ctx->h[0] ^= 0x01010000u ^ ((uint32_t)keylen << 8) ^ (uint32_t)ctx->outlen;

    if (key && keylen > 0) {
        uint8_t kblock[WG_BLAKE2S_BLOCK_LEN];
        memset(kblock, 0, sizeof(kblock));
        memcpy(kblock, key, keylen <= sizeof(kblock) ? keylen : sizeof(kblock));
        wg_blake2s_update(ctx, kblock, sizeof(kblock));
        wg_memzero(kblock, sizeof(kblock));
    }
}

void wg_blake2s_update(wg_blake2s_ctx_t *ctx, const uint8_t *in, size_t inlen)
{
    if (!in || inlen == 0) return;

    while (inlen > 0) {
        if (ctx->buflen == WG_BLAKE2S_BLOCK_LEN) {
            add_counter(ctx, WG_BLAKE2S_BLOCK_LEN);
            compress_block(ctx, ctx->buf, false);
            ctx->buflen = 0;
        }
        size_t take = WG_BLAKE2S_BLOCK_LEN - ctx->buflen;
        if (take > inlen) take = inlen;
        memcpy(ctx->buf + ctx->buflen, in, take);
        ctx->buflen += take;
        in += take;
        inlen -= take;
    }
}

void wg_blake2s_final(wg_blake2s_ctx_t *ctx, uint8_t *out)
{
    add_counter(ctx, (uint32_t)ctx->buflen);
    if (ctx->buflen < WG_BLAKE2S_BLOCK_LEN) {
        memset(ctx->buf + ctx->buflen, 0, WG_BLAKE2S_BLOCK_LEN - ctx->buflen);
    }
    compress_block(ctx, ctx->buf, true);

    uint8_t digest[32];
    for (int i = 0; i < 8; i++) {
        wg_store_le32(digest + i * 4, ctx->h[i]);
    }
    memcpy(out, digest, ctx->outlen);
    wg_memzero(digest, sizeof(digest));
    wg_memzero(ctx, sizeof(*ctx));
}

void wg_blake2s(uint8_t *out, size_t outlen,
                const uint8_t *key, size_t keylen,
                const uint8_t *in, size_t inlen)
{
    wg_blake2s_ctx_t ctx;
    wg_blake2s_init(&ctx, outlen, key, keylen);
    wg_blake2s_update(&ctx, in, inlen);
    wg_blake2s_final(&ctx, out);
}

void wg_hmac_blake2s(uint8_t out[32],
                     const uint8_t *key, size_t keylen,
                     const uint8_t *data, size_t datalen)
{
    uint8_t ipad[WG_BLAKE2S_BLOCK_LEN];
    uint8_t opad[WG_BLAKE2S_BLOCK_LEN];
    uint8_t khash[32];
    uint8_t inner[32];

    memset(ipad, 0x36, sizeof(ipad));
    memset(opad, 0x5c, sizeof(opad));

    const uint8_t *kptr = key;
    size_t klen = keylen;
    if (klen > WG_BLAKE2S_BLOCK_LEN) {
        wg_blake2s(khash, 32, NULL, 0, key, keylen);
        kptr = khash;
        klen = 32;
    }
    for (size_t i = 0; i < klen; i++) {
        ipad[i] ^= kptr[i];
        opad[i] ^= kptr[i];
    }

    wg_blake2s_ctx_t ctx;
    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, ipad, sizeof(ipad));
    if (data && datalen > 0) {
        wg_blake2s_update(&ctx, data, datalen);
    }
    wg_blake2s_final(&ctx, inner);

    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, opad, sizeof(opad));
    wg_blake2s_update(&ctx, inner, sizeof(inner));
    wg_blake2s_final(&ctx, out);

    wg_memzero(ipad, sizeof(ipad));
    wg_memzero(opad, sizeof(opad));
    wg_memzero(khash, sizeof(khash));
    wg_memzero(inner, sizeof(inner));
}

static void kdf_expand(uint8_t *t1, uint8_t *t2, uint8_t *t3,
                       const uint8_t key[32],
                       const uint8_t *input, size_t input_len)
{
    uint8_t prk[32];
    uint8_t tmp[33];
    uint8_t out1[32];
    uint8_t out2[32];
    uint8_t out3[32];

    wg_hmac_blake2s(prk, key, 32, input, input_len);

    tmp[0] = 0x01;
    wg_hmac_blake2s(out1, prk, 32, tmp, 1);

    if (t2 || t3) {
        memcpy(tmp, out1, 32);
        tmp[32] = 0x02;
        wg_hmac_blake2s(out2, prk, 32, tmp, 33);
    }
    if (t3) {
        memcpy(tmp, out2, 32);
        tmp[32] = 0x03;
        wg_hmac_blake2s(out3, prk, 32, tmp, 33);
    }

    if (t1) memcpy(t1, out1, 32);
    if (t2) memcpy(t2, out2, 32);
    if (t3) memcpy(t3, out3, 32);

    wg_memzero(prk, sizeof(prk));
    wg_memzero(tmp, sizeof(tmp));
    wg_memzero(out1, sizeof(out1));
    wg_memzero(out2, sizeof(out2));
    wg_memzero(out3, sizeof(out3));
}

void wg_kdf1(uint8_t t1[32], const uint8_t key[32], const uint8_t *input, size_t input_len)
{
    kdf_expand(t1, NULL, NULL, key, input, input_len);
}

void wg_kdf2(uint8_t t1[32], uint8_t t2[32], const uint8_t key[32], const uint8_t *input, size_t input_len)
{
    kdf_expand(t1, t2, NULL, key, input, input_len);
}

void wg_kdf3(uint8_t t1[32], uint8_t t2[32], uint8_t t3[32], const uint8_t key[32], const uint8_t *input, size_t input_len)
{
    kdf_expand(t1, t2, t3, key, input, input_len);
}
