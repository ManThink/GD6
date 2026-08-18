#pragma once

#include <stdint.h>
#include <stddef.h>

#include "esp_err.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t wifi_ap_init(void);
esp_err_t wifi_ap_deinit(void);
bool wifi_ap_is_started(void);
esp_netif_t *wifi_ap_get_netif(void);

/** 用当前 Soft-AP SSID 作为 DHCP hostname 写入 netif（须在该口 DHCP 启动前调用）。 */
esp_err_t wifi_ap_apply_hostname(esp_netif_t *netif);

/** SSID 从 global_conf.json 的 GatewayID 生成；密码、信道和最大连接数从 wifi_ap.json 加载；输出参数可为 NULL。 */
esp_err_t wifi_ap_config_load(char *ssid, size_t ssid_len,
                              char *password, size_t pw_len,
                              uint8_t *channel, uint8_t *max_conn);

/** 保存密码、信道和最大连接数，并使用 GatewayID 生成的 SSID 重新应用 AP。 */
esp_err_t wifi_ap_config_save(const char *password,
                              uint8_t channel, uint8_t max_conn);

/** 当前 WiFi 射频是否启用（true=已 start）。 */
bool wifi_is_enabled(void);

/** 运行时开/关整个 WiFi 射频（AP+STA）。
 *  en=true  -> esp_wifi_start() 并按配置发起 STA 连接；
 *  en=false -> esp_wifi_stop()；
 *  persist=true 时把 wifi_enabled 写回 /spiffs/wifi_ap.json。 */
esp_err_t wifi_set_enabled(bool en, bool persist);

/* ---- STA (station) uplink ---- */
esp_netif_t *wifi_sta_get_netif(void);
bool wifi_sta_is_connected(void);
/** Fill ssid/ip buffers and rssi with current STA info. Returns connected state. */
bool wifi_sta_get_info(char *ssid, size_t ssid_len, char *ip, size_t ip_len, int *rssi);
/** Load STA config from /spiffs/wifi_ap.json (wifi_sta section). Out params may be NULL. */
esp_err_t wifi_sta_config_load(char *ssid, size_t ssid_len, char *password, size_t pw_len, bool *enabled);
/** Save STA config and (re)connect asynchronously. */
esp_err_t wifi_sta_config_save(const char *ssid, const char *password, bool enabled);

typedef struct {
    char    ssid[33];
    int     rssi;
    uint8_t channel;
    int     authmode;
} wifi_scan_entry_t;
/** Blocking scan of nearby APs. Fills up to `max` entries into `out`, sets *count. */
esp_err_t wifi_scan(wifi_scan_entry_t *out, uint16_t *count, uint16_t max);

#ifdef __cplusplus
}
#endif
