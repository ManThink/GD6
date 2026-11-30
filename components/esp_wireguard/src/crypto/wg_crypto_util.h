#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WG_KEY_LEN      32
#define WG_KEY_B64_LEN  44  /* without NUL */

void wg_memzero(void *ptr, size_t len);
bool wg_consttime_eq(const uint8_t *a, const uint8_t *b, size_t len);
bool wg_is_zero(const uint8_t *buf, size_t len);

void wg_random_bytes(uint8_t *out, size_t len);

/* Canonical 32-byte WireGuard Base64 (always 44 chars + NUL). */
bool wg_base64_encode_key(const uint8_t key[WG_KEY_LEN], char out[WG_KEY_B64_LEN + 1]);
bool wg_base64_decode_key(const char *b64, uint8_t out[WG_KEY_LEN]);
bool wg_key_validate_b64(const char *b64);

static inline uint32_t wg_load_le32(const uint8_t *p)
{
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint64_t wg_load_le64(const uint8_t *p)
{
    return ((uint64_t)wg_load_le32(p)) |
           ((uint64_t)wg_load_le32(p + 4) << 32);
}

static inline void wg_store_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline void wg_store_le64(uint8_t *p, uint64_t v)
{
    wg_store_le32(p, (uint32_t)(v & 0xffffffffu));
    wg_store_le32(p + 4, (uint32_t)(v >> 32));
}

static inline void wg_store_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static inline void wg_store_be64(uint8_t *p, uint64_t v)
{
    wg_store_be32(p, (uint32_t)(v >> 32));
    wg_store_be32(p + 4, (uint32_t)(v & 0xffffffffu));
}

static inline uint32_t wg_rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static inline uint32_t wg_rotl32(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32u - n));
}

#ifdef __cplusplus
}
#endif
