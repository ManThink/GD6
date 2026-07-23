#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MQTT_BRIDGE_CONFIG_PATH     "/spiffs/mqtt_bridge_config.json"
#define MQTT_BRIDGE_CA_PATH         "/spiffs/mqtt_ca.pem"
#define MQTT_BRIDGE_CLIENT_CRT_PATH "/spiffs/mqtt_client.crt"
#define MQTT_BRIDGE_CLIENT_KEY_PATH "/spiffs/mqtt_client.key"

#define MQTT_BRIDGE_DEFAULT_PORT_UP 1700
#define MQTT_BRIDGE_DEFAULT_PORT_DN 1701
#define MQTT_BRIDGE_DEFAULT_KEEPALIVE 60

typedef struct {
    bool        use_bundle;     /* true: ESP-IDF certificate bundle for CA; false: ca_path file */
    bool        client_auth;    /* true: load client cert + key for mTLS */
} mqtt_bridge_tls_t;

typedef struct {
    bool                enabled;
    char                broker_uri[160];    /* mqtt:// or mqtts:// */
    char                client_id[64];      /* empty -> derive from gateway_ID at runtime */
    char                username[64];
    char                password[64];
    int                 qos_up;             /* 0 or 1 */
    int                 qos_dn;             /* 0 or 1 */
    int                 keepalive;          /* seconds */
    bool                clean_session;
    mqtt_bridge_tls_t   tls;
    int                 local_port_up;      /* UDP port the bridge listens for PUSH_DATA */
    int                 local_port_dn;      /* UDP port the bridge listens for PULL_DATA */
} mqtt_bridge_config_t;

/** Load config from SPIFFS. Returns OK with defaults on missing file. */
esp_err_t mqtt_bridge_config_load(mqtt_bridge_config_t *out);

/** Save config to SPIFFS. */
esp_err_t mqtt_bridge_config_save(const mqtt_bridge_config_t *cfg);

/** Apply defaults in-place. */
void mqtt_bridge_config_defaults(mqtt_bridge_config_t *out);

#ifdef __cplusplus
}
#endif
