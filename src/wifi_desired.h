#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef WIFI_DESIRED_HOST_TEST
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_STATE 0x103
#else
#include "esp_err.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_DESIRED_SSID_CAP     33
#define WIFI_DESIRED_PASSWORD_CAP 65
#define WIFI_DESIRED_STORE_PATH   "/spiffs/wifi_ap.json"

typedef struct {
    bool has_enabled;
    bool enabled;
    bool has_ssid;
    char ssid[WIFI_DESIRED_SSID_CAP];
    bool has_password;
    char password[WIFI_DESIRED_PASSWORD_CAP];
} wifi_desired_sta_patch_t;

typedef struct {
    bool has_rf_enabled;
    bool rf_enabled;
    bool has_password;
    char password[WIFI_DESIRED_PASSWORD_CAP];
    bool has_channel;
    uint8_t channel;
    bool has_max_connections;
    uint8_t max_connections;
    bool has_sta;
    wifi_desired_sta_patch_t sta;
} wifi_desired_patch_t;

typedef struct {
    bool enabled;
    char ssid[WIFI_DESIRED_SSID_CAP];
    bool password_set;
} wifi_desired_sta_view_t;

typedef struct {
    bool rf_enabled;
    char ssid[WIFI_DESIRED_SSID_CAP];
    uint8_t channel;
    uint8_t max_connections;
    bool password_set;
    wifi_desired_sta_view_t sta;
} wifi_desired_view_t;

esp_err_t wifi_desired_set(const wifi_desired_patch_t *patch);
esp_err_t wifi_desired_get(wifi_desired_view_t *view);
esp_err_t wifi_desired_boot(void);
esp_err_t wifi_desired_replace_store(const void *bytes, size_t len);

#ifdef __cplusplus
}
#endif
