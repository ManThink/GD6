#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_WIREGUARD_KEY_B64_LEN    44
#define ESP_WIREGUARD_MAX_ALLOWED_IPS 8

typedef struct {
    ip4_addr_t ip;       /* network address (host bits masked) */
    uint8_t    prefix;   /* 0..32 */
} esp_wireguard_cidr_t;

typedef struct {
    const char          *private_key;          /* 44-char base64 */
    const char          *peer_public_key;      /* 44-char base64 */
    const char          *preshared_key;        /* optional, NULL or "" = none */
    ip4_addr_t           local_ip;             /* tunnel interface IPv4 */
    uint16_t             listen_port;          /* 0 = ephemeral */
    uint16_t             mtu;                  /* 1280..1420 */
    ip4_addr_t           endpoint_ip;          /* resolved peer IPv4 */
    uint16_t             endpoint_port;        /* 1..65535 */
    uint16_t             persistent_keepalive; /* seconds, 0 = off */
    esp_wireguard_cidr_t allowed_ips[ESP_WIREGUARD_MAX_ALLOWED_IPS];
    size_t               allowed_ip_count;
    struct netif        *underlying_netif;     /* active physical uplink netif */
} esp_wireguard_config_t;

typedef struct {
    bool       peer_up;
    int64_t    last_handshake_epoch;
    int32_t    last_handshake_age_s;  /* -1 if never */
    uint32_t   handshake_count;
    uint64_t   tx_bytes;
    uint64_t   rx_bytes;
    uint32_t   tx_packets;
    uint32_t   rx_packets;
    ip4_addr_t endpoint_ip;
} esp_wireguard_stats_t;

typedef struct esp_wireguard_dev *esp_wireguard_handle_t;

/* Keypair helpers (safe to call from any task, independent of active tunnel). */
bool esp_wireguard_generate_keypair(char priv_b64[ESP_WIREGUARD_KEY_B64_LEN + 1],
                                    char pub_b64[ESP_WIREGUARD_KEY_B64_LEN + 1]);
bool esp_wireguard_derive_public_key(const char *priv_b64,
                                     char pub_b64[ESP_WIREGUARD_KEY_B64_LEN + 1]);
bool esp_wireguard_key_valid(const char *b64);

/* Tunnel lifecycle (thread-safe: marshals lwIP operations to tcpip_thread). */
esp_err_t esp_wireguard_init(const esp_wireguard_config_t *cfg,
                             esp_wireguard_handle_t *out_handle);
esp_err_t esp_wireguard_connect(esp_wireguard_handle_t handle);
esp_err_t esp_wireguard_disconnect(esp_wireguard_handle_t handle);
esp_err_t esp_wireguard_deinit(esp_wireguard_handle_t handle);

/* Roaming: switch underlying physical netif and/or resolved endpoint IP and re-handshake. */
esp_err_t esp_wireguard_update_uplink(esp_wireguard_handle_t handle,
                                      struct netif *underlying_netif,
                                      const ip4_addr_t *endpoint_ip);

esp_err_t esp_wireguard_get_stats(esp_wireguard_handle_t handle,
                                  esp_wireguard_stats_t *out);

#ifdef __cplusplus
}
#endif
