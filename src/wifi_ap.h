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

/** 当前 Wi-Fi 射频是否已在运行时打开（协议栈已 start）。不是 GET 里的期望值。 */
bool wifi_is_enabled(void);

/* ---- STA 上行观察 ---- */
esp_netif_t *wifi_sta_get_netif(void);
bool wifi_sta_is_connected(void);
/** 填入当前 STA 的 ssid/ip/rssi。返回是否已连上。 */
bool wifi_sta_get_info(char *ssid, size_t ssid_len, char *ip, size_t ip_len, int *rssi);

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
