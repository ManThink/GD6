#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_APN_DEFAULT        "cmnet"
#define CELL_CONFIG_PATH        "/spiffs/cellular_config.json"

typedef enum {
    CELL_PRIORITY_BACKUP = 0,   /* Ethernet primary, 4G as fallback */
    CELL_PRIORITY_PRIMARY = 1,  /* 4G primary, Ethernet as fallback */
} cell_priority_t;

typedef enum {
    CELL_SIM_UNKNOWN = 0,
    CELL_SIM_ABSENT,
    CELL_SIM_PIN_REQUIRED,
    CELL_SIM_READY,
    CELL_SIM_ERROR,
} cell_sim_state_t;

typedef enum {
    CELL_REG_UNKNOWN = 0,
    CELL_REG_NOT_REGISTERED,
    CELL_REG_SEARCHING,
    CELL_REG_DENIED,
    CELL_REG_HOME,
    CELL_REG_ROAMING,
} cell_reg_state_t;

typedef enum {
    CELL_ACT_UNKNOWN = -1,
    CELL_ACT_GSM = 0,
    CELL_ACT_UTRAN = 2,
    CELL_ACT_LTE = 7,
} cell_access_tech_t;

typedef struct {
    bool                 enabled;
    char                 apn[32];
    char                 username[32];
    char                 password[32];
    char                 pin[16];
    cell_priority_t      priority;
} cell_config_t;

typedef struct {
    bool                 modem_present;
    cell_sim_state_t     sim_state;
    cell_reg_state_t     reg_state;
    int                  rssi_dbm;
    int                  csq_raw;
    int                  ber;
    char                 operator_name[32];
    cell_access_tech_t   access_tech;
    char                 imei[20];
    char                 iccid[24];
    char                 apn_active[32];
    bool                 ppp_connected;
    esp_netif_ip_info_t  ip_info;
} cell_status_t;

/** Non-blocking init. Loads config from SPIFFS and starts supervisor task. */
esp_err_t cellular_4g_init(void);

/** Tear down. NULL-safe. */
esp_err_t cellular_4g_deinit(void);

/** True if PPP has an IP. */
bool cellular_4g_is_connected(void);

/** Block until PPP gets an IP, or timeout. */
esp_err_t cellular_4g_wait_for_ip(uint32_t timeout_ms);

/** Copy current status snapshot. Thread-safe. */
esp_err_t cellular_4g_get_status(cell_status_t *out);

/** PPP netif handle, NULL before init. */
esp_netif_t *cellular_4g_get_netif(void);

/** Load config from SPIFFS. Falls back to defaults on missing keys. */
esp_err_t cellular_config_load(cell_config_t *out);

/** Save config back to SPIFFS. */
esp_err_t cellular_config_save(const cell_config_t *cfg);

/** CSQ raw value (0-31, 99=unknown) to bar count (0-4). */
int cellular_csq_to_bars(int csq);

#ifdef __cplusplus
}
#endif
