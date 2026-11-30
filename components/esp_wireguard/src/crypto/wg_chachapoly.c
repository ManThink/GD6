#include "wg_chachapoly.h"
#include "wg_crypto_util.h"

#include <string.h>

/* ---- ChaCha20 / HChaCha20 (RFC 8439) ---- */

static inline void quarter_round(uint32_t s[16], int a, int b, int c, int d)
{
    s[a] += s[b]; s[d] = wg_rotl32(s[d] ^ s[a], 16);
    s[c] += s[d]; s[b] = wg_rotl32(s[b] ^ s[c], 12);
    s[a] += s[b]; s[d] = wg_rotl32(s[d] ^ s[a], 8);
    s[c] += s[d]; s[b] = wg_rotl32(s[b] ^ s[c], 7);
}

static void chacha20_core(uint32_t out[16], const uint32_t in[16])
{
    uint32_t x[16];
    memcpy(x, in, sizeof(x));

    for (int i = 0; i < 10; i++) {
        quarter_round(x, 0, 4,  8, 12);
        quarter_round(x, 1, 5,  9, 13);
        quarter_round(x, 2, 6, 10, 14);
        quarter_round(x, 3, 7, 11, 15);
        quarter_round(x, 0, 5, 10, 15);
        quarter_round(x, 1, 6, 11, 12);
        quarter_round(x, 2, 7,  8, 13);
        quarter_round(x, 3, 4,  9, 14);
    }

    memcpy(out, x, sizeof(x));
    wg_memzero(x, sizeof(x));
}

static void chacha20_setup_state(uint32_t st[16], const uint8_t key[32],
                                 uint32_t counter, const uint8_t nonce[12])
{
    st[0] = 0x61707865u;
    st[1] = 0x3320646eu;
    st[2] = 0x79622d32u;
    st[3] = 0x6b206574u;
    for (int i = 0; i < 8; i++) {
        st[4 + i] = wg_load_le32(key + i * 4);
    }
    st[12] = counter;
    st[13] = wg_load_le32(nonce + 0);
    st[14] = wg_load_le32(nonce + 4);
    st[15] = wg_load_le32(nonce + 8);
}

void wg_chacha20_xor(uint8_t *out, const uint8_t *in, size_t len,
                     const uint8_t key[32], const uint8_t nonce[12], uint32_t counter)
{
    uint32_t st[16];
    uint32_t block[16];
    uint8_t keystream[64];

    chacha20_setup_state(st, key, counter, nonce);

    while (len > 0) {
        chacha20_core(block, st);
        for (int i = 0; i < 16; i++) {
            wg_store_le32(keystream + i * 4, block[i] + st[i]);
        }
        st[12]++;

        size_t take = len < 64 ? len : 64;
        for (size_t i = 0; i < take; i++) {
            out[i] = (uint8_t)(in[i] ^ keystream[i]);
        }
        out += take;
        in += take;
        len -= take;
    }

    wg_memzero(st, sizeof(st));
    wg_memzero(block, sizeof(block));
    wg_memzero(keystream, sizeof(keystream));
}

void wg_hchacha20(uint8_t out_key[32], const uint8_t key[32], const uint8_t nonce16[16])
{
    uint32_t st[16];
    uint32_t out[16];

    st[0] = 0x61707865u;
    st[1] = 0x3320646eu;
    st[2] = 0x79622d32u;
    st[3] = 0x6b206574u;
    for (int i = 0; i < 8; i++) {
        st[4 + i] = wg_load_le32(key + i * 4);
    }
    for (int i = 0; i < 4; i++) {
        st[12 + i] = wg_load_le32(nonce16 + i * 4);
    }

    chacha20_core(out, st);
    for (int i = 0; i < 4; i++) {
        wg_store_le32(out_key + i * 4, out[i]);
        wg_store_le32(out_key + 16 + i * 4, out[12 + i]);
    }

    wg_memzero(st, sizeof(st));
    wg_memzero(out, sizeof(out));
}

/* ---- Poly1305 (RFC 8439, 5x26-bit limbs mod 2^130 - 5) ---- */

typedef struct {
    uint32_t r[5];
    uint32_t s[4];
    uint32_t h[5];
    uint32_t pad[4];
    uint8_t  buf[16];
    size_t   buflen;
} poly1305_state_t;

static void poly1305_init(poly1305_state_t *st, const uint8_t otkey[32])
{
    uint8_t rk[16];
    memcpy(rk, otkey, 16);
    /* RFC 8439 Section 2.5 clamping */
    rk[3]  &= 15u;
    rk[7]  &= 15u;
    rk[11] &= 15u;
    rk[15] &= 15u;
    rk[4]  &= 252u;
    rk[8]  &= 252u;
    rk[12] &= 252u;

    st->r[0] = (wg_load_le32(rk + 0)) & 0x3ffffffu;
    st->r[1] = (wg_load_le32(rk + 3) >> 2) & 0x3ffffffu;
    st->r[2] = (wg_load_le32(rk + 6) >> 4) & 0x3ffffffu;
    st->r[3] = (wg_load_le32(rk + 9) >> 6) & 0x3ffffffu;
    st->r[4] = (wg_load_le32(rk + 12) >> 8) & 0x3ffffffu;

    st->s[0] = st->r[1] * 5u;
    st->s[1] = st->r[2] * 5u;
    st->s[2] = st->r[3] * 5u;
    st->s[3] = st->r[4] * 5u;

    memset(st->h, 0, sizeof(st->h));
    for (int i = 0; i < 4; i++) {
        st->pad[i] = wg_load_le32(otkey + 16 + i * 4);
    }
    st->buflen = 0;
    wg_memzero(rk, sizeof(rk));
}

static void poly1305_block(poly1305_state_t *st, const uint8_t *data, size_t len)
{
    uint8_t blk[17];
    memset(blk, 0, sizeof(blk));
    memcpy(blk, data, len);
    blk[len] = 1u;

    uint32_t h0 = st->h[0] + ((wg_load_le32(blk + 0)) & 0x3ffffffu);
    uint32_t h1 = st->h[1] + ((wg_load_le32(blk + 3) >> 2) & 0x3ffffffu);
    uint32_t h2 = st->h[2] + ((wg_load_le32(blk + 6) >> 4) & 0x3ffffffu);
    uint32_t h3 = st->h[3] + ((wg_load_le32(blk + 9) >> 6) & 0x3ffffffu);
    uint32_t h4 = st->h[4] + ((wg_load_le32(blk + 12) >> 8) | ((uint32_t)blk[16] << 24));

    uint64_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
    uint64_t s1 = st->s[0], s2 = st->s[1], s3 = st->s[2], s4 = st->s[3];

    uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
    uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
    uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
    uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
    uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

    uint64_t c;
    c = d0 >> 26; h0 = (uint32_t)(d0 & 0x3ffffffu); d1 += c;
    c = d1 >> 26; h1 = (uint32_t)(d1 & 0x3ffffffu); d2 += c;
    c = d2 >> 26; h2 = (uint32_t)(d2 & 0x3ffffffu); d3 += c;
    c = d3 >> 26; h3 = (uint32_t)(d3 & 0x3ffffffu); d4 += c;
    c = d4 >> 26; h4 = (uint32_t)(d4 & 0x3ffffffu); h0 += (uint32_t)(c * 5u);
    c = h0 >> 26; h0 &= 0x3ffffffu; h1 += (uint32_t)c;

    st->h[0] = h0;
    st->h[1] = h1;
    st->h[2] = h2;
    st->h[3] = h3;
    st->h[4] = h4;
    wg_memzero(blk, sizeof(blk));
}

static void poly1305_update(poly1305_state_t *st, const uint8_t *msg, size_t len)
{
    if (!msg || len == 0) return;

    if (st->buflen > 0) {
        size_t need = 16 - st->buflen;
        size_t take = len < need ? len : need;
        memcpy(st->buf + st->buflen, msg, take);
        st->buflen += take;
        msg += take;
        len -= take;
        if (st->buflen == 16) {
            poly1305_block(st, st->buf, 16);
            st->buflen = 0;
        }
    }

    while (len >= 16) {
        poly1305_block(st, msg, 16);
        msg += 16;
        len -= 16;
    }

    if (len > 0) {
        memcpy(st->buf, msg, len);
        st->buflen = len;
    }
}

static void poly1305_finish(poly1305_state_t *st, uint8_t tag[16])
{
    if (st->buflen > 0) {
        poly1305_block(st, st->buf, st->buflen);
        st->buflen = 0;
    }

    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
    uint32_t c;

    c = h1 >> 26; h1 &= 0x3ffffffu; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffffu; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffffu; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffffu; h0 += c * 5u;
    c = h0 >> 26; h0 &= 0x3ffffffu; h1 += c;

    /* Compute g = h + 5 - 2^130; if h >= 2^130 - 5, select g in constant time. */
    uint32_t g0 = h0 + 5u; c = g0 >> 26; g0 &= 0x3ffffffu;
    uint32_t g1 = h1 + c;  c = g1 >> 26; g1 &= 0x3ffffffu;
    uint32_t g2 = h2 + c;  c = g2 >> 26; g2 &= 0x3ffffffu;
    uint32_t g3 = h3 + c;  c = g3 >> 26; g3 &= 0x3ffffffu;
    uint32_t g4 = h4 + c - (1u << 26);

    uint32_t mask = (g4 >> 31) - 1u; /* 0xffffffff if g4 >= 0 (no borrow), else 0 */
    h0 = (h0 & ~mask) | (g0 & mask);
    h1 = (h1 & ~mask) | (g1 & mask);
    h2 = (h2 & ~mask) | (g2 & mask);
    h3 = (h3 & ~mask) | (g3 & mask);
    h4 = (h4 & ~mask) | (g4 & mask);

    /* Pack 128 low bits into four 32-bit words and add pad mod 2^128. */
    uint64_t f0 = ((uint64_t)h0 | ((uint64_t)h1 << 26)) & 0xffffffffu;
    uint64_t f1 = (((uint64_t)h1 >> 6) | ((uint64_t)h2 << 20)) & 0xffffffffu;
    uint64_t f2 = (((uint64_t)h2 >> 12) | ((uint64_t)h3 << 14)) & 0xffffffffu;
    uint64_t f3 = (((uint64_t)h3 >> 18) | ((uint64_t)h4 << 8)) & 0xffffffffu;

    f0 += st->pad[0];
    f1 += st->pad[1] + (f0 >> 32);
    f2 += st->pad[2] + (f1 >> 32);
    f3 += st->pad[3] + (f2 >> 32);

    wg_store_le32(tag + 0,  (uint32_t)f0);
    wg_store_le32(tag + 4,  (uint32_t)f1);
    wg_store_le32(tag + 8,  (uint32_t)f2);
    wg_store_le32(tag + 12, (uint32_t)f3);

    wg_memzero(st, sizeof(*st));
}

void wg_poly1305_mac(uint8_t tag[16], const uint8_t *msg, size_t len, const uint8_t otkey[32])
{
    poly1305_state_t st;
    poly1305_init(&st, otkey);
    poly1305_update(&st, msg, len);
    poly1305_finish(&st, tag);
}

/* ---- ChaCha20-Poly1305 & XChaCha20-Poly1305 AEAD ---- */

static void compute_aead_tag(uint8_t tag[16],
                             const uint8_t *aad, size_t aad_len,
                             const uint8_t *ct, size_t ct_len,
                             const uint8_t nonce[12], const uint8_t key[32])
{
    static const uint8_t zeros[16] = {0};
    uint8_t otkey[32];
    memset(otkey, 0, sizeof(otkey));
    wg_chacha20_xor(otkey, otkey, sizeof(otkey), key, nonce, 0);

    poly1305_state_t st;
    poly1305_init(&st, otkey);
    wg_memzero(otkey, sizeof(otkey));

    if (aad && aad_len > 0) {
        poly1305_update(&st, aad, aad_len);
        size_t pad = (16u - (aad_len & 15u)) & 15u;
        if (pad > 0) poly1305_update(&st, zeros, pad);
    }
    if (ct && ct_len > 0) {
        poly1305_update(&st, ct, ct_len);
        size_t pad = (16u - (ct_len & 15u)) & 15u;
        if (pad > 0) poly1305_update(&st, zeros, pad);
    }

    uint8_t lens[16];
    wg_store_le64(lens, (uint64_t)aad_len);
    wg_store_le64(lens + 8, (uint64_t)ct_len);
    poly1305_update(&st, lens, sizeof(lens));
    poly1305_finish(&st, tag);
}

void wg_chacha20poly1305_encrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                                 const uint8_t *aad, size_t aad_len,
                                 const uint8_t nonce[12], const uint8_t key[32])
{
    if (src_len > 0) {
        wg_chacha20_xor(dst, src, src_len, key, nonce, 1);
    }
    compute_aead_tag(dst + src_len, aad, aad_len, dst, src_len, nonce, key);
}

bool wg_chacha20poly1305_decrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                                 const uint8_t *aad, size_t aad_len,
                                 const uint8_t nonce[12], const uint8_t key[32])
{
    if (src_len < WG_AEAD_TAG_LEN) return false;
    size_t pt_len = src_len - WG_AEAD_TAG_LEN;
    uint8_t expected_tag[WG_AEAD_TAG_LEN];

    compute_aead_tag(expected_tag, aad, aad_len, src, pt_len, nonce, key);
    bool valid = wg_consttime_eq(expected_tag, src + pt_len, WG_AEAD_TAG_LEN);
    wg_memzero(expected_tag, sizeof(expected_tag));
    if (!valid) return false;

    if (pt_len > 0) {
        wg_chacha20_xor(dst, src, pt_len, key, nonce, 1);
    }
    return true;
}

void wg_aead_encrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                     const uint8_t *aad, size_t aad_len,
                     uint64_t nonce_counter, const uint8_t key[32])
{
    uint8_t nonce[12];
    memset(nonce, 0, 4);
    wg_store_le64(nonce + 4, nonce_counter);
    wg_chacha20poly1305_encrypt(dst, src, src_len, aad, aad_len, nonce, key);
    wg_memzero(nonce, sizeof(nonce));
}

bool wg_aead_decrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                     const uint8_t *aad, size_t aad_len,
                     uint64_t nonce_counter, const uint8_t key[32])
{
    uint8_t nonce[12];
    memset(nonce, 0, 4);
    wg_store_le64(nonce + 4, nonce_counter);
    bool ok = wg_chacha20poly1305_decrypt(dst, src, src_len, aad, aad_len, nonce, key);
    wg_memzero(nonce, sizeof(nonce));
    return ok;
}

void wg_xaead_encrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                      const uint8_t *aad, size_t aad_len,
                      const uint8_t nonce[24], const uint8_t key[32])
{
    uint8_t subkey[32];
    uint8_t subnonce[12];
    wg_hchacha20(subkey, key, nonce);
    memset(subnonce, 0, 4);
    memcpy(subnonce + 4, nonce + 16, 8);
    wg_chacha20poly1305_encrypt(dst, src, src_len, aad, aad_len, subnonce, subkey);
    wg_memzero(subkey, sizeof(subkey));
    wg_memzero(subnonce, sizeof(subnonce));
}

bool wg_xaead_decrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                      const uint8_t *aad, size_t aad_len,
                      const uint8_t nonce[24], const uint8_t key[32])
{
    uint8_t subkey[32];
    uint8_t subnonce[12];
    wg_hchacha20(subkey, key, nonce);
    memset(subnonce, 0, 4);
    memcpy(subnonce + 4, nonce + 16, 8);
    bool ok = wg_chacha20poly1305_decrypt(dst, src, src_len, aad, aad_len, subnonce, subkey);
    wg_memzero(subkey, sizeof(subkey));
    wg_memzero(subnonce, sizeof(subnonce));
    return ok;
}
