#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WG_AEAD_KEY_LEN     32
#define WG_AEAD_TAG_LEN     16
#define WG_XAEAD_NONCE_LEN  24

void wg_chacha20_xor(uint8_t *out, const uint8_t *in, size_t len,
                     const uint8_t key[32], const uint8_t nonce[12], uint32_t counter);

void wg_hchacha20(uint8_t out_key[32], const uint8_t key[32], const uint8_t nonce16[16]);

void wg_poly1305_mac(uint8_t tag[16], const uint8_t *msg, size_t len, const uint8_t otkey[32]);

/* WireGuard AEAD: 12-byte nonce is 4 zero bytes + 64-bit LE counter. */
void wg_aead_encrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                     const uint8_t *aad, size_t aad_len,
                     uint64_t nonce_counter, const uint8_t key[32]);

bool wg_aead_decrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                     const uint8_t *aad, size_t aad_len,
                     uint64_t nonce_counter, const uint8_t key[32]);

/* Standard RFC 8439 ChaCha20-Poly1305 with explicit 12-byte nonce (for vectors & XChaCha20). */
void wg_chacha20poly1305_encrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                                 const uint8_t *aad, size_t aad_len,
                                 const uint8_t nonce[12], const uint8_t key[32]);

bool wg_chacha20poly1305_decrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                                 const uint8_t *aad, size_t aad_len,
                                 const uint8_t nonce[12], const uint8_t key[32]);

/* XChaCha20-Poly1305 with 24-byte nonce (WireGuard Cookie Reply). */
void wg_xaead_encrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                      const uint8_t *aad, size_t aad_len,
                      const uint8_t nonce[24], const uint8_t key[32]);

bool wg_xaead_decrypt(uint8_t *dst, const uint8_t *src, size_t src_len,
                      const uint8_t *aad, size_t aad_len,
                      const uint8_t nonce[24], const uint8_t key[32]);

#ifdef __cplusplus
}
#endif
