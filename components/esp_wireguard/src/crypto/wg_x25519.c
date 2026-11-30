#include "wg_x25519.h"
#include "wg_crypto_util.h"

#include <string.h>

/*
 * RFC 7748 X25519 over GF(2^255 - 19).
 * Each field element uses 16 non-negative uint64_t limbs in radix 2^16.
 * Keeping limbs strictly non-negative avoids signed-shift portability issues.
 */
typedef uint64_t fe_t[16];

static void fe_carry(fe_t v)
{
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 15; i++) {
            uint64_t c = v[i] >> 16;
            v[i] &= 0xffffu;
            v[i + 1] += c;
        }
        uint64_t c = v[15] >> 16;
        v[15] &= 0xffffu;
        v[0] += c * 38u;
    }
}

static void fe_from_bytes(fe_t out, const uint8_t in[32])
{
    for (int i = 0; i < 16; i++) {
        out[i] = (uint64_t)in[i * 2] | ((uint64_t)in[i * 2 + 1] << 8);
    }
    /* RFC 7748 Section 5: mask bit 255 of u-coordinate. */
    out[15] &= 0x7fffu;
}

static void fe_to_bytes(uint8_t out[32], const fe_t in)
{
    static const uint64_t p_limbs[16] = {
        0xffedu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
        0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0x7fffu,
    };

    fe_t t;
    memcpy(t, in, sizeof(t));
    fe_carry(t);
    fe_carry(t);

    /* Reduce modulo p = 2^255 - 19 twice in constant time. */
    for (int iter = 0; iter < 2; iter++) {
        fe_t d;
        uint64_t borrow = 0;
        for (int i = 0; i < 16; i++) {
            uint64_t diff = t[i] - p_limbs[i] - borrow;
            d[i] = diff & 0xffffu;
            borrow = (diff >> 63) & 1u;
        }
        uint64_t mask = borrow - 1u; /* all-1s if t >= p, 0 otherwise */
        for (int i = 0; i < 16; i++) {
            t[i] = (t[i] & ~mask) | (d[i] & mask);
        }
    }

    for (int i = 0; i < 16; i++) {
        out[i * 2]     = (uint8_t)(t[i] & 0xffu);
        out[i * 2 + 1] = (uint8_t)((t[i] >> 8) & 0xffu);
    }
    wg_memzero(t, sizeof(t));
}

static void fe_add(fe_t out, const fe_t a, const fe_t b)
{
    for (int i = 0; i < 16; i++) {
        out[i] = a[i] + b[i];
    }
    fe_carry(out);
}

static void fe_sub(fe_t out, const fe_t a, const fe_t b)
{
    /* Add 4p = (2^17 - 76) + sum_{i=1..15}(2^17 - 2)*2^(16i) so limbs stay >= 0. */
    out[0] = a[0] + 130996u - b[0];
    for (int i = 1; i < 16; i++) {
        out[i] = a[i] + 131070u - b[i];
    }
    fe_carry(out);
}

static void fe_mul(fe_t out, const fe_t a, const fe_t b)
{
    uint64_t prod[31];
    memset(prod, 0, sizeof(prod));

    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < 16; j++) {
            prod[i + j] += a[i] * b[j];
        }
    }
    for (int i = 0; i < 15; i++) {
        prod[i] += prod[i + 16] * 38u;
    }
    for (int i = 0; i < 16; i++) {
        out[i] = prod[i];
    }
    fe_carry(out);
}

static void fe_sq(fe_t out, const fe_t a)
{
    fe_mul(out, a, a);
}

static void fe_sq_n(fe_t out, const fe_t a, int n)
{
    fe_t tmp;
    memcpy(tmp, a, sizeof(tmp));
    for (int i = 0; i < n; i++) {
        fe_sq(tmp, tmp);
    }
    memcpy(out, tmp, sizeof(tmp));
}

static void fe_cswap(fe_t a, fe_t b, uint64_t swap_bit)
{
    uint64_t mask = 0u - (swap_bit & 1u);
    for (int i = 0; i < 16; i++) {
        uint64_t diff = mask & (a[i] ^ b[i]);
        a[i] ^= diff;
        b[i] ^= diff;
    }
}

/* Invert in GF(2^255 - 19): z^(p-2) = z^(2^255 - 21). */
static void fe_inv(fe_t out, const fe_t z)
{
    fe_t z2, z9, z11, t0, t1, t2;

    fe_sq(z2, z);                 /* z^2 */
    fe_sq_n(t0, z2, 2);           /* z^8 */
    fe_mul(z9, t0, z);            /* z^9 */
    fe_mul(z11, z9, z2);          /* z^11 */
    fe_sq(t0, z11);               /* z^22 */
    fe_mul(t0, t0, z9);           /* t0 = z^(2^5 - 1) */

    fe_sq_n(t1, t0, 5);
    fe_mul(t1, t1, t0);           /* t1 = z^(2^10 - 1) */

    fe_sq_n(t0, t1, 10);
    fe_mul(t0, t0, t1);           /* t0 = z^(2^20 - 1) */

    fe_sq_n(t2, t0, 20);
    fe_mul(t2, t2, t0);           /* t2 = z^(2^40 - 1) */

    fe_sq_n(t2, t2, 10);
    fe_mul(t2, t2, t1);           /* t2 = z^(2^50 - 1) */

    fe_sq_n(t0, t2, 50);
    fe_mul(t0, t0, t2);           /* t0 = z^(2^100 - 1) */

    fe_sq_n(t1, t0, 100);
    fe_mul(t1, t1, t0);           /* t1 = z^(2^200 - 1) */

    fe_sq_n(t1, t1, 50);
    fe_mul(t1, t1, t2);           /* t1 = z^(2^250 - 1) */

    fe_sq_n(out, t1, 5);
    fe_mul(out, out, z11);        /* z^(2^255 - 21) */
}

void wg_x25519_clamp(uint8_t scalar[32])
{
    scalar[0]  &= 248u;
    scalar[31] &= 127u;
    scalar[31] |= 64u;
}

bool wg_x25519(uint8_t shared[32], const uint8_t scalar[32], const uint8_t peer_u[32])
{
    uint8_t k[32];
    memcpy(k, scalar, 32);
    wg_x25519_clamp(k);

    fe_t x1, x2, z2, x3, z3;
    fe_t a, aa, b, bb, c, d, a24;

    fe_from_bytes(x1, peer_u);
    memset(x2, 0, sizeof(x2)); x2[0] = 1u;
    memset(z2, 0, sizeof(z2));
    memcpy(x3, x1, sizeof(x3));
    memset(z3, 0, sizeof(z3)); z3[0] = 1u;

    /* a24 = (486662 - 2) / 4 = 121665 = 0x1db41 */
    memset(a24, 0, sizeof(a24));
    a24[0] = 0xdb41u;
    a24[1] = 0x0001u;

    uint64_t swap = 0;
    for (int bit = 254; bit >= 0; bit--) {
        uint64_t kt = (uint64_t)((k[bit >> 3] >> (bit & 7)) & 1u);
        swap ^= kt;
        fe_cswap(x2, x3, swap);
        fe_cswap(z2, z3, swap);
        swap = kt;

        fe_add(a, x2, z2);
        fe_sq(aa, a);
        fe_sub(b, x2, z2);
        fe_sq(bb, b);
        fe_add(c, x3, z3);
        fe_sub(d, x3, z3);
        fe_mul(d, d, a);          /* da */
        fe_mul(c, c, b);          /* cb */

        fe_add(a, d, c);          /* da + cb */
        fe_sq(x3, a);
        fe_sub(b, d, c);          /* da - cb */
        fe_sq(a, b);
        fe_mul(z3, x1, a);

        fe_sub(b, aa, bb);        /* e = aa - bb */
        fe_mul(x2, aa, bb);
        fe_mul(a, a24, b);
        fe_add(a, aa, a);
        fe_mul(z2, b, a);
    }

    fe_cswap(x2, x3, swap);
    fe_cswap(z2, z3, swap);

    fe_inv(a, z2);
    fe_mul(x2, x2, a);
    fe_to_bytes(shared, x2);

    wg_memzero(k, sizeof(k));
    wg_memzero(x2, sizeof(x2));
    wg_memzero(z2, sizeof(z2));
    wg_memzero(x3, sizeof(x3));
    wg_memzero(z3, sizeof(z3));
    wg_memzero(a, sizeof(a));
    wg_memzero(b, sizeof(b));

    return !wg_is_zero(shared, 32);
}

void wg_x25519_base(uint8_t pub[32], const uint8_t scalar[32])
{
    uint8_t basepoint[32];
    memset(basepoint, 0, sizeof(basepoint));
    basepoint[0] = 9u;
    (void)wg_x25519(pub, scalar, basepoint);
}
