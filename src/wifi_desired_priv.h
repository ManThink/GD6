#pragma once

#include "wifi_desired.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool rf_enabled;
    char password[WIFI_DESIRED_PASSWORD_CAP];
    uint8_t channel;
    uint8_t max_connections;
    bool sta_enabled;
    char sta_ssid[WIFI_DESIRED_SSID_CAP];
    char sta_password[WIFI_DESIRED_PASSWORD_CAP];
} wifi_desired_state_t;

typedef enum {
    WIFI_PLAN_UNCHANGED = 0,
    WIFI_PLAN_STA_NOW,
    WIFI_PLAN_RF_ON_NOW,
    WIFI_PLAN_SOFTAP_DEFER,
    WIFI_PLAN_RF_OFF_DEFER,
} wifi_apply_kind_t;

/* 执行现场：不入库、不进 GET。 */
typedef struct {
    bool stack_up;
    bool softap_started;
    bool defer_pending;
} wifi_desired_scene_t;

typedef enum {
    WIFI_VERDICT_FAIL = 0,
    WIFI_VERDICT_APPLY_NOW,
    WIFI_VERDICT_APPLY_DEFER,
    WIFI_VERDICT_IDLE,
} wifi_desired_verdict_action_t;

/* 推迟命运：不入库、不进 GET、不进线协议。 */
typedef enum {
    WIFI_DEFER_UNCHANGED = 0,
    WIFI_DEFER_REFRESH,
    WIFI_DEFER_CANCEL,
    WIFI_DEFER_REPLACE,
} wifi_desired_defer_fate_t;

typedef struct {
    wifi_desired_verdict_action_t action;
    wifi_apply_kind_t kind;
    wifi_desired_defer_fate_t defer_fate;
} wifi_desired_verdict_t;

void wifi_desired_set_store_path(const char *path);
void wifi_desired_load(wifi_desired_state_t *out);

esp_err_t wifi_desired_commit(const wifi_desired_patch_t *patch,
                              const wifi_desired_scene_t *scene,
                              wifi_desired_state_t *out_state,
                              wifi_desired_view_t *out_view,
                              wifi_desired_verdict_t *out_verdict);

#ifndef WIFI_DESIRED_HOST_TEST
void wifi_desired_capture_scene(wifi_desired_scene_t *scene);
esp_err_t wifi_desired_execute(const wifi_desired_state_t *state,
                               const wifi_desired_verdict_t *verdict);
#endif

#ifdef __cplusplus
}
#endif
