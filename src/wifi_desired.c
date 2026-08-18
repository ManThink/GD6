#include "wifi_desired_priv.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "parson.h"

#ifndef WIFI_DESIRED_HOST_TEST
#include "esp_log.h"
static const char *TAG = "wifi_desired";
#else
#define ESP_LOGE(tag, fmt, ...) ((void)0)
#define ESP_LOGW(tag, fmt, ...) ((void)0)
#endif

#define DEFAULT_AP_PASSWORD "lgw12345678"
#define DEFAULT_CHANNEL     1
#define DEFAULT_MAX_CONN    4
#define DEFAULT_AP_SSID     "LGW-Config"

static const char *s_store_path = WIFI_DESIRED_STORE_PATH;

void wifi_desired_set_store_path(const char *path)
{
    if (path && path[0]) s_store_path = path;
}

static void state_defaults(wifi_desired_state_t *st)
{
    memset(st, 0, sizeof(*st));
    st->rf_enabled = true;
    strncpy(st->password, DEFAULT_AP_PASSWORD, sizeof(st->password) - 1);
    st->channel = DEFAULT_CHANNEL;
    st->max_connections = DEFAULT_MAX_CONN;
}

static void copy_str(char *dst, size_t dst_sz, const char *src)
{
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (src) strncpy(dst, src, dst_sz - 1);
}

static void load_state(wifi_desired_state_t *st)
{
    state_defaults(st);
    JSON_Value *root = json_parse_file(s_store_path);
    if (!root) return;

    JSON_Object *obj = json_value_get_object(root);
    if (!obj) {
        json_value_free(root);
        return;
    }

    JSON_Value *en = json_object_get_value(obj, "wifi_enabled");
    if (en && json_value_get_type(en) == JSONBoolean)
        st->rf_enabled = json_object_get_boolean(obj, "wifi_enabled") == 1;

    JSON_Object *ap = json_object_get_object(obj, "wifi_ap");
    if (ap) {
        const char *pw = json_object_get_string(ap, "password");
        if (pw) copy_str(st->password, sizeof(st->password), pw);
        JSON_Value *chv = json_object_get_value(ap, "channel");
        if (chv && json_value_get_type(chv) == JSONNumber)
            st->channel = (uint8_t)json_object_get_number(ap, "channel");
        JSON_Value *mcv = json_object_get_value(ap, "max_connections");
        if (mcv && json_value_get_type(mcv) == JSONNumber)
            st->max_connections = (uint8_t)json_object_get_number(ap, "max_connections");
    }

    JSON_Object *sta = json_object_get_object(obj, "wifi_sta");
    if (sta) {
        if (json_object_get_value(sta, "enabled") &&
            json_value_get_type(json_object_get_value(sta, "enabled")) == JSONBoolean)
            st->sta_enabled = json_object_get_boolean(sta, "enabled") == 1;
        const char *ssid = json_object_get_string(sta, "ssid");
        if (ssid) copy_str(st->sta_ssid, sizeof(st->sta_ssid), ssid);
        const char *spw = json_object_get_string(sta, "password");
        if (spw) copy_str(st->sta_password, sizeof(st->sta_password), spw);
    }

    json_value_free(root);
}

void wifi_desired_load(wifi_desired_state_t *st)
{
    if (!st) return;
    load_state(st);
}

static bool state_same(const wifi_desired_state_t *a, const wifi_desired_state_t *b)
{
    return a->rf_enabled == b->rf_enabled &&
           a->channel == b->channel &&
           a->max_connections == b->max_connections &&
           strcmp(a->password, b->password) == 0 &&
           a->sta_enabled == b->sta_enabled &&
           strcmp(a->sta_ssid, b->sta_ssid) == 0 &&
           strcmp(a->sta_password, b->sta_password) == 0;
}

static void merge_patch(wifi_desired_state_t *st, const wifi_desired_patch_t *patch)
{
    if (!patch) return;

    if (patch->has_rf_enabled) st->rf_enabled = patch->rf_enabled;
    if (patch->has_password && patch->password[0])
        copy_str(st->password, sizeof(st->password), patch->password);
    if (patch->has_channel) st->channel = patch->channel;
    if (patch->has_max_connections) st->max_connections = patch->max_connections;

    if (!patch->has_sta) return;

    if (patch->sta.has_enabled) st->sta_enabled = patch->sta.enabled;
    if (patch->sta.has_ssid && patch->sta.ssid[0])
        copy_str(st->sta_ssid, sizeof(st->sta_ssid), patch->sta.ssid);
    if (patch->sta.has_password && patch->sta.password[0])
        copy_str(st->sta_password, sizeof(st->sta_password), patch->sta.password);
}

static wifi_apply_kind_t plan_kind(const wifi_desired_state_t *before,
                                   const wifi_desired_state_t *after,
                                   const wifi_desired_patch_t *patch)
{
    bool radio_off = before->rf_enabled && !after->rf_enabled;
    bool radio_on = !before->rf_enabled && after->rf_enabled;
    bool ap_changed = strcmp(before->password, after->password) != 0 ||
                      before->channel != after->channel ||
                      before->max_connections != after->max_connections;
    bool sta_changed = before->sta_enabled != after->sta_enabled ||
                       strcmp(before->sta_ssid, after->sta_ssid) != 0 ||
                       strcmp(before->sta_password, after->sta_password) != 0;

    if (radio_off) return WIFI_PLAN_RF_OFF_DEFER;
    if (radio_on) return WIFI_PLAN_RF_ON_NOW;
    if (ap_changed && after->rf_enabled) return WIFI_PLAN_SOFTAP_DEFER;
    if (patch && patch->has_sta && after->rf_enabled) {
        /* 显式打开 STA 启用且 SSID 非空：立刻关联（含已开再保存）。 */
        if (patch->sta.has_enabled && after->sta_enabled && after->sta_ssid[0])
            return WIFI_PLAN_STA_NOW;
        if (sta_changed) return WIFI_PLAN_STA_NOW;
    }
    return WIFI_PLAN_UNCHANGED;
}

static esp_err_t persist_state(const wifi_desired_state_t *st)
{
    JSON_Value *root = json_value_init_object();
    if (!root) return ESP_ERR_NO_MEM;
    JSON_Object *obj = json_value_get_object(root);
    json_object_set_boolean(obj, "wifi_enabled", st->rf_enabled);

    json_object_set_value(obj, "wifi_ap", json_value_init_object());
    JSON_Object *ap = json_object_get_object(obj, "wifi_ap");
    json_object_set_string(ap, "password", st->password);
    json_object_set_number(ap, "channel", st->channel);
    json_object_set_number(ap, "max_connections", st->max_connections);

    json_object_set_value(obj, "wifi_sta", json_value_init_object());
    JSON_Object *sta = json_object_get_object(obj, "wifi_sta");
    json_object_set_boolean(sta, "enabled", st->sta_enabled);
    json_object_set_string(sta, "ssid", st->sta_ssid);
    json_object_set_string(sta, "password", st->sta_password);

    JSON_Status s = json_serialize_to_file_pretty(root, s_store_path);
    json_value_free(root);
    if (s != JSONSuccess) {
        ESP_LOGE(TAG, "write %s failed", s_store_path);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static bool format_ap_ssid(const char *gateway_id, char *ssid, size_t ssid_len)
{
    const char *prefix = "GD6-";
    const size_t gid_len = 16;
    const size_t out_len = 20;
    if (!gateway_id || !ssid || ssid_len <= out_len || strlen(gateway_id) != gid_len)
        return false;
    for (size_t i = 0; i < gid_len; ++i) {
        char ch = gateway_id[i];
        if (!((ch >= '0' && ch <= '9') ||
              (ch >= 'a' && ch <= 'f') ||
              (ch >= 'A' && ch <= 'F')))
            return false;
    }
    memcpy(ssid, prefix, 4);
    for (size_t i = 0; i < gid_len; ++i) {
        char ch = gateway_id[i];
        ssid[4 + i] = (ch >= 'a' && ch <= 'f') ? (char)(ch - ('a' - 'A')) : ch;
    }
    ssid[out_len] = '\0';
    return true;
}

static void fill_softap_ssid(char *ssid, size_t ssid_len)
{
    if (!ssid || ssid_len == 0) return;
    ssid[0] = '\0';
    JSON_Value *root = json_parse_file_with_comments("/spiffs/global_conf.json");
#ifdef WIFI_DESIRED_HOST_TEST
    /* host 测试可用与 store 同目录的 global_conf.json */
    if (!root) {
        const char *store = s_store_path;
        char buf[260];
        const char *slash = strrchr(store, '/');
        const char *bslash = strrchr(store, '\\');
        const char *sep = bslash && (!slash || bslash > slash) ? bslash : slash;
        if (sep) {
            size_t n = (size_t)(sep - store + 1);
            if (n < sizeof(buf) - 20) {
                memcpy(buf, store, n);
                strcpy(buf + n, "global_conf.json");
                root = json_parse_file_with_comments(buf);
            }
        } else {
            root = json_parse_file_with_comments("global_conf.json");
        }
    }
#endif
    if (root) {
        JSON_Object *object = json_value_get_object(root);
        JSON_Object *gw = object ? json_object_get_object(object, "gateway_conf") : NULL;
        const char *gid = gw ? json_object_get_string(gw, "gateway_ID") : NULL;
        bool ok = format_ap_ssid(gid, ssid, ssid_len);
        json_value_free(root);
        if (ok) return;
    }
    copy_str(ssid, ssid_len, DEFAULT_AP_SSID);
}

static void view_from_state(wifi_desired_view_t *view, const wifi_desired_state_t *st)
{
    memset(view, 0, sizeof(*view));
    view->rf_enabled = st->rf_enabled;
    view->channel = st->channel;
    view->max_connections = st->max_connections;
    view->password_set = st->password[0] != '\0';
    view->sta.enabled = st->sta_enabled;
    copy_str(view->sta.ssid, sizeof(view->sta.ssid), st->sta_ssid);
    view->sta.password_set = st->sta_password[0] != '\0';
    fill_softap_ssid(view->ssid, sizeof(view->ssid));
}

static void decide_verdict(wifi_desired_verdict_t *verdict,
                           wifi_apply_kind_t kind,
                           const wifi_desired_scene_t *scene)
{
    verdict->kind = kind;
    verdict->defer_fate = WIFI_DEFER_UNCHANGED;
    if (kind == WIFI_PLAN_UNCHANGED) {
        verdict->action = WIFI_VERDICT_IDLE;
        return;
    }
    if (!scene->stack_up) {
        verdict->action = WIFI_VERDICT_FAIL;
        return;
    }
    if ((kind == WIFI_PLAN_SOFTAP_DEFER || kind == WIFI_PLAN_RF_OFF_DEFER) &&
        scene->softap_started) {
        verdict->action = WIFI_VERDICT_APPLY_DEFER;
        if (scene->defer_pending)
            verdict->defer_fate = WIFI_DEFER_REPLACE;
        return;
    }
    verdict->action = WIFI_VERDICT_APPLY_NOW;
    if (scene->defer_pending)
        verdict->defer_fate = (kind == WIFI_PLAN_STA_NOW)
            ? WIFI_DEFER_REFRESH
            : WIFI_DEFER_CANCEL;
}

esp_err_t wifi_desired_commit(const wifi_desired_patch_t *patch,
                              const wifi_desired_scene_t *scene,
                              wifi_desired_state_t *out_state,
                              wifi_desired_view_t *out_view,
                              wifi_desired_verdict_t *out_verdict)
{
    if (!scene || !out_state || !out_view || !out_verdict)
        return ESP_ERR_INVALID_ARG;

    wifi_desired_state_t before;
    load_state(&before);
    wifi_desired_state_t after = before;
    merge_patch(&after, patch);
    wifi_apply_kind_t kind = plan_kind(&before, &after, patch);
    decide_verdict(out_verdict, kind, scene);

    if (out_verdict->action == WIFI_VERDICT_FAIL) {
        *out_state = before;
        view_from_state(out_view, &before);
        return ESP_FAIL;
    }

    if (!state_same(&before, &after)) {
        esp_err_t err = persist_state(&after);
        if (err != ESP_OK) return err;
    }

    *out_state = after;
    view_from_state(out_view, &after);
    return ESP_OK;
}

esp_err_t wifi_desired_get(wifi_desired_view_t *view)
{
    if (!view) return ESP_ERR_INVALID_ARG;
    wifi_desired_state_t st;
    load_state(&st);
    view_from_state(view, &st);
    return ESP_OK;
}

esp_err_t wifi_desired_replace_store(const void *bytes, size_t len)
{
    if (!bytes || len == 0) return ESP_ERR_INVALID_ARG;
    FILE *f = fopen(s_store_path, "wb");
    if (!f) return ESP_FAIL;
    size_t wr = fwrite(bytes, 1, len, f);
    fclose(f);
    return wr == len ? ESP_OK : ESP_FAIL;
}

#ifndef WIFI_DESIRED_HOST_TEST
esp_err_t wifi_desired_set(const wifi_desired_patch_t *patch)
{
    wifi_desired_scene_t scene;
    wifi_desired_state_t state;
    wifi_desired_view_t view;
    wifi_desired_verdict_t verdict;
    wifi_desired_capture_scene(&scene);
    esp_err_t err = wifi_desired_commit(patch, &scene, &state, &view, &verdict);
    if (err != ESP_OK) return err;
    return wifi_desired_execute(&state, &verdict);
}
#endif
