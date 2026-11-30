#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "wireguard_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WG_VPN_STATE_DISABLED = 0,
    WG_VPN_STATE_WAITING_UPLINK,
    WG_VPN_STATE_WAITING_TIME,
    WG_VPN_STATE_RESOLVING,
    WG_VPN_STATE_CONNECTING,
    WG_VPN_STATE_CONNECTED,
    WG_VPN_STATE_ERROR,
} wg_vpn_state_t;

typedef struct {
    bool           enabled;
    wg_vpn_state_t state;
    bool           peer_up;
    bool           time_synced;
    char           interface_ip[WIREGUARD_ADDR_BUF];
    char           public_key[WIREGUARD_KEY_B64_BUF];
    char           endpoint[WIREGUARD_ENDPOINT_BUF + 8]; /* host:port */
    char           endpoint_ip[16];
    char           uplink[16];       /* "none" | "eth" | "wifi" | "cellular" */
    char           routing_mode[16]; /* "split" | "full" */
    int64_t        last_handshake_epoch;
    int32_t        last_handshake_age_s; /* -1 if never */
    uint32_t       uptime_s;
    uint64_t       tx_bytes;
    uint64_t       rx_bytes;
    uint32_t       tx_packets;
    uint32_t       rx_packets;
    uint32_t       handshake_count;
    char           last_error[96];
} wireguard_status_t;

const char *wireguard_vpn_state_str(wg_vpn_state_t st);

/** Non-blocking init. Loads config from SPIFFS; spawns supervisor only if enabled. */
esp_err_t wireguard_vpn_init(void);

/** Hot-reload config from SPIFFS and restart/stop tunnel accordingly. */
esp_err_t wireguard_vpn_apply_config(void);

/** Stop supervisor and tear down tunnel cleanly. */
esp_err_t wireguard_vpn_stop(void);

/** True if persisted/active config has enabled=true. */
bool wireguard_vpn_is_enabled(void);

/** True if tunnel peer handshake is currently up. */
bool wireguard_vpn_is_connected(void);

/** Wait up to timeout_ms for initial handshake (returns immediately if disabled). */
bool wireguard_vpn_wait_ready(uint32_t timeout_ms);

/** Thread-safe runtime status snapshot. */
void wireguard_vpn_get_status(wireguard_status_t *out);

#ifdef __cplusplus
}
#endif
