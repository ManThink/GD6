#include "wg_crypto_util.h"

#include <string.h>

#ifndef WIREGUARD_HOST_TEST
#include "esp_random.h"
#endif

static const char k_b64_alpha[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void wg_memzero(void *ptr, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len--) {
        *p++ = 0;
    }
}

bool wg_consttime_eq(const uint8_t *a, const uint8_t *b, size_t len)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool wg_is_zero(const uint8_t *buf, size_t len)
{
    uint8_t acc = 0;
    for (size_t i = 0; i < len; i++) {
        acc |= buf[i];
    }
    return acc == 0;
}

#ifndef WIREGUARD_HOST_TEST
void wg_random_bytes(uint8_t *out, size_t len)
{
    if (out && len > 0) {
        esp_fill_random(out, len);
    }
}
#endif

bool wg_base64_encode_key(const uint8_t key[WG_KEY_LEN], char out[WG_KEY_B64_LEN + 1])
{
    if (!key || !out) return false;
    size_t j = 0;
    for (size_t i = 0; i < 30; i += 3) {
        uint32_t triple = ((uint32_t)key[i] << 16) |
                          ((uint32_t)key[i + 1] << 8) |
                          ((uint32_t)key[i + 2]);
        out[j++] = k_b64_alpha[(triple >> 18) & 0x3fu];
        out[j++] = k_b64_alpha[(triple >> 12) & 0x3fu];
        out[j++] = k_b64_alpha[(triple >> 6) & 0x3fu];
        out[j++] = k_b64_alpha[triple & 0x3fu];
    }
    /* Last 2 bytes (indices 30, 31) -> 3 chars + '=' */
    uint32_t tail = ((uint32_t)key[30] << 16) | ((uint32_t)key[31] << 8);
    out[j++] = k_b64_alpha[(tail >> 18) & 0x3fu];
    out[j++] = k_b64_alpha[(tail >> 12) & 0x3fu];
    out[j++] = k_b64_alpha[(tail >> 6) & 0x3fu];
    out[j++] = '=';
    out[j] = '\0';
    return true;
}

static int b64_val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool wg_base64_decode_key(const char *b64, uint8_t out[WG_KEY_LEN])
{
    if (!b64 || !out) return false;
    if (strlen(b64) != WG_KEY_B64_LEN) return false;
    if (b64[43] != '=') return false;

    uint8_t tmp[WG_KEY_LEN];
    size_t o = 0;
    for (size_t i = 0; i < 40; i += 4) {
        int v0 = b64_val(b64[i]);
        int v1 = b64_val(b64[i + 1]);
        int v2 = b64_val(b64[i + 2]);
        int v3 = b64_val(b64[i + 3]);
        if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) return false;
        uint32_t triple = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) |
                          ((uint32_t)v2 << 6) | (uint32_t)v3;
        tmp[o++] = (uint8_t)((triple >> 16) & 0xffu);
        tmp[o++] = (uint8_t)((triple >> 8) & 0xffu);
        tmp[o++] = (uint8_t)(triple & 0xffu);
    }

    int v0 = b64_val(b64[40]);
    int v1 = b64_val(b64[41]);
    int v2 = b64_val(b64[42]);
    if (v0 < 0 || v1 < 0 || v2 < 0) return false;
    /* Lower 2 bits of v2 must be zero for canonical encoding of 2 bytes. */
    if ((v2 & 0x03) != 0) return false;

    uint32_t tail = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) | ((uint32_t)v2 << 6);
    tmp[o++] = (uint8_t)((tail >> 16) & 0xffu);
    tmp[o++] = (uint8_t)((tail >> 8) & 0xffu);

    memcpy(out, tmp, WG_KEY_LEN);
    wg_memzero(tmp, sizeof(tmp));
    return true;
}

bool wg_key_validate_b64(const char *b64)
{
    uint8_t tmp[WG_KEY_LEN];
    bool ok = wg_base64_decode_key(b64, tmp);
    wg_memzero(tmp, sizeof(tmp));
    return ok;
}
