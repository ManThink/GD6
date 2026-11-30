#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void wg_x25519_clamp(uint8_t scalar[32]);

/* Returns false if the resulting shared secret is the all-zero low-order point. */
bool wg_x25519(uint8_t shared[32], const uint8_t scalar[32], const uint8_t peer_u[32]);

void wg_x25519_base(uint8_t pub[32], const uint8_t scalar[32]);

#ifdef __cplusplus
}
#endif
