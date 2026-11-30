#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef WIREGUARD_HOST_TEST
typedef int esp_err_t;
#define ESP_OK               0
#define ESP_FAIL            -1
#define ESP_ERR_NO_MEM       0x101
#define ESP_ERR_INVALID_ARG  0x102
#define ESP_ERR_INVALID_STATE 0x103
#else
#include "esp_err.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define WIREGUARD_CONFIG_PATH         "/spiffs/wireguard_config.json"
#define WIREGUARD_KEY_B64_LEN         44
#define WIREGUARD_KEY_B64_BUF         (WIREGUARD_KEY_B64_LEN + 1)
#define WIREGUARD_ADDR_BUF            24   /* "255.255.255.255/32\0" */
#define WIREGUARD_ENDPOINT_BUF        129
#define WIREGUARD_MAX_ALLOWED_IPS     8
#define WIREGUARD_DEFAULT_MTU         1420
#define WIREGUARD_MIN_MTU             1280
#define WIREGUARD_MAX_MTU             1420
#define WIREGUARD_DEFAULT_PORT        51820
#define WIREGUARD_DEFAULT_KEEPALIVE   25

typedef struct {
    char     public_key[WIREGUARD_KEY_B64_BUF];
    char     preshared_key[WIREGUARD_KEY_B64_BUF];
    char     endpoint[WIREGUARD_ENDPOINT_BUF];
    uint16_t port;
    char     allowed_ips[WIREGUARD_MAX_ALLOWED_IPS][WIREGUARD_ADDR_BUF];
    size_t   allowed_ip_count;
    uint16_t persistent_keepalive;
} wireguard_peer_config_t;

typedef struct {
    bool                    enabled;
    char                    private_key[WIREGUARD_KEY_B64_BUF];
    char                    address[WIREGUARD_ADDR_BUF];
    uint16_t                listen_port;
    uint16_t                mtu;
    wireguard_peer_config_t peer;
} wireguard_config_t;

void wireguard_config_defaults(wireguard_config_t *out);

/**
 * Parse IPv4 CIDR ("a.b.c.d/p") or bare IPv4 ("a.b.c.d", treated as /32).
 * Rejects leading zeros, out-of-range octets/prefix, and trailing junk.
 * When normalize_network is true, host bits are masked off in normalized output.
 */
bool wireguard_config_parse_cidr(const char *str,
                                 uint32_t *ip_be_out,
                                 uint8_t *prefix_out,
                                 bool allow_zero_prefix,
                                 bool normalize_network,
                                 char *normalized,
                                 size_t norm_sz);

/** Strict hostname or IPv4 check (rejects empty, ports, paths, leading-zero IP). */
bool wireguard_config_host_valid(const char *host);

/** Validate full configuration. Returns true if valid; otherwise writes message into err_buf. */
bool wireguard_config_validate(const wireguard_config_t *cfg,
                               char *err_buf,
                               size_t err_sz);

/** True if peer.allowed_ips contains 0.0.0.0/0 (full tunnel mode). */
bool wireguard_config_is_full_tunnel(const wireguard_config_t *cfg);

/** Load from SPIFFS (with .bak fallback). Missing file returns ESP_OK with defaults. */
esp_err_t wireguard_config_load(wireguard_config_t *out);

/** Atomic save to SPIFFS (.tmp + fsync + .bak swap). */
esp_err_t wireguard_config_save(const wireguard_config_t *cfg);

/** Override config path in host tests. */
void wireguard_config_set_path_for_test(const char *path);

#ifdef __cplusplus
}
#endif
