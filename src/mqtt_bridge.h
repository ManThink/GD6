#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "mqtt_bridge_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool        enabled;            /* config.enabled snapshot */
    bool        broker_connected;
    char        broker_uri[160];
    char        last_disconnect_reason[64];
    uint32_t    uptime_s;           /* since last broker connect */

    /* counters */
    uint32_t    rx_uplink_count;        /* PUSH_DATA received from pkt_fwd */
    uint32_t    tx_publish_count;       /* MQTT publishes that returned success */
    uint32_t    publish_error_count;    /* MQTT publishes that failed or were dropped */
    uint32_t    rx_subscribe_count;     /* MQTT downlink messages received from broker */
    uint32_t    tx_pullresp_count;      /* PULL_RESP datagrams sent to pkt_fwd */

    /* most recent activity timestamps (ms since boot) */
    uint64_t    last_uplink_ms;
    uint64_t    last_downlink_ms;
} mqtt_bridge_status_t;

/** Start the bridge (non-blocking). Reads config from SPIFFS, binds UDP
 *  sockets, registers the pkt_fwd target override hook, kicks off worker
 *  tasks and esp-mqtt's auto-reconnect loop. Safe to call when enabled=false
 *  in config -- in that case it loads config but does not bind / connect. */
esp_err_t mqtt_bridge_start(void);

/** Stop the bridge. Unsubscribes hook, stops esp-mqtt client, closes UDP
 *  sockets, joins worker tasks. */
esp_err_t mqtt_bridge_stop(void);

/** Reload config from SPIFFS and restart the bridge in-place. */
esp_err_t mqtt_bridge_apply_config(void);

/** True if the bridge is currently active (config.enabled and start succeeded). */
bool mqtt_bridge_is_active(void);

/** Copy out current status snapshot (thread-safe). */
esp_err_t mqtt_bridge_get_status(mqtt_bridge_status_t *out);

#ifdef __cplusplus
}
#endif
