#include "wifi_ap.h"

#include <stdbool.h>
#include <string.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_mac.h"
#include "lwip/ip_addr.h"

#include "parson.h"

static const char *TAG = "wifi_ap";

#define BIT_AP_STARTED  BIT0

static esp_netif_t        *s_ap_netif       = NULL;
static EventGroupHandle_t  s_ap_event_grp   = NULL;
static bool                s_initialized    = false;

static esp_netif_t        *s_sta_netif      = NULL;
static volatile bool       s_sta_connected  = false;
static volatile bool       s_sta_enabled    = false;
static volatile bool       s_wifi_enabled   = true;
static SemaphoreHandle_t   s_apply_mtx      = NULL;

/* ---- Defaults (used when SPIFFS config is unavailable) ---- */
#define WIFI_AP_DEFAULT_SSID         "LGW-Config"
#define WIFI_AP_DEFAULT_PASSWORD     "lgw12345678"
#define WIFI_AP_DEFAULT_CHANNEL      1
#define WIFI_AP_DEFAULT_MAX_CONN     4
#define WIFI_AP_GATEWAY_ID_LEN       16
#define WIFI_AP_SSID_PREFIX          "GD6-"
#define WIFI_AP_GENERATED_SSID_LEN   20

#define WIFI_AP_IP                   "192.168.4.1"
#define WIFI_AP_NETMASK              "255.255.255.0"
#define WIFI_AP_GATEWAY              "192.168.4.1"

/* ---- event handler ---- */
static void wifi_event_cb(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch (id) {
    case WIFI_EVENT_AP_START:
        ESP_LOGI(TAG, "AP started");
        xEventGroupSetBits(s_ap_event_grp, BIT_AP_STARTED);
        break;
    case WIFI_EVENT_AP_STOP:
        ESP_LOGI(TAG, "AP stopped");
        xEventGroupClearBits(s_ap_event_grp, BIT_AP_STARTED);
        break;
    case WIFI_EVENT_AP_STACONNECTED: {
        wifi_event_ap_staconnected_t *ev = (wifi_event_ap_staconnected_t *)data;
        ESP_LOGI(TAG, "Station " MACSTR " connected, AID=%d",
                 MAC2STR(ev->mac), ev->aid);
        break;
    }
    case WIFI_EVENT_AP_STADISCONNECTED: {
        wifi_event_ap_stadisconnected_t *ev = (wifi_event_ap_stadisconnected_t *)data;
        ESP_LOGI(TAG, "Station " MACSTR " disconnected, AID=%d",
                 MAC2STR(ev->mac), ev->aid);
        break;
    }
    case WIFI_EVENT_STA_START:
        ESP_LOGI(TAG, "STA start");
        if (s_sta_enabled && s_wifi_enabled) {
            esp_wifi_connect();
        }
        break;
    case WIFI_EVENT_STA_CONNECTED:
        ESP_LOGI(TAG, "STA connected to AP");
        break;
    case WIFI_EVENT_STA_DISCONNECTED:
        s_sta_connected = false;
        if (s_sta_enabled && s_wifi_enabled) {
            ESP_LOGW(TAG, "STA disconnected; reconnecting");
            esp_wifi_connect();
        } else {
            ESP_LOGI(TAG, "STA disconnected (disabled)");
        }
        break;
    default:
        break;
    }
}

/* Only flips the connected flag; net_route_mgr handles routing on IP_EVENT. */
static void sta_got_ip_cb(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    s_sta_connected = true;
}

static bool format_ap_ssid(const char *gateway_id, char *ssid, size_t ssid_len)
{
    if (!gateway_id || !ssid || ssid_len <= WIFI_AP_GENERATED_SSID_LEN ||
        strlen(gateway_id) != WIFI_AP_GATEWAY_ID_LEN) {
        return false;
    }

    for (size_t i = 0; i < WIFI_AP_GATEWAY_ID_LEN; ++i) {
        char ch = gateway_id[i];
        if (!((ch >= '0' && ch <= '9') ||
              (ch >= 'a' && ch <= 'f') ||
              (ch >= 'A' && ch <= 'F'))) {
            return false;
        }
    }

    memcpy(ssid, WIFI_AP_SSID_PREFIX, sizeof(WIFI_AP_SSID_PREFIX) - 1);
    for (size_t i = 0; i < WIFI_AP_GATEWAY_ID_LEN; ++i) {
        char ch = gateway_id[i];
        ssid[sizeof(WIFI_AP_SSID_PREFIX) - 1 + i] =
            (ch >= 'a' && ch <= 'f') ? (char)(ch - ('a' - 'A')) : ch;
    }
    ssid[WIFI_AP_GENERATED_SSID_LEN] = '\0';
    return true;
}

static bool load_ap_ssid_from_gateway_id(char *ssid, size_t ssid_len)
{
    JSON_Value *root = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (!root) return false;

    JSON_Object *object = json_value_get_object(root);
    JSON_Object *gateway = object ? json_object_get_object(object, "gateway_conf") : NULL;
    const char *gateway_id = gateway ? json_object_get_string(gateway, "gateway_ID") : NULL;
    bool ok = format_ap_ssid(gateway_id, ssid, ssid_len);
    json_value_free(root);
    return ok;
}

static void generate_ap_ssid(char *ssid, size_t ssid_len)
{
    if (!ssid || ssid_len == 0) return;
    if (load_ap_ssid_from_gateway_id(ssid, ssid_len)) return;

    strncpy(ssid, WIFI_AP_DEFAULT_SSID, ssid_len - 1);
    ssid[ssid_len - 1] = '\0';
    ESP_LOGE(TAG, "gateway_ID missing or invalid; using fallback AP SSID");
}

/* ---- load AP settings from /spiffs/wifi_ap.json ---- */
static bool load_ap_settings_from_file(char *password, size_t pw_len,
                                       uint8_t *channel, uint8_t *max_conn)
{
    JSON_Value *root = json_parse_file("/spiffs/wifi_ap.json");
    if (!root) return false;

    JSON_Object *obj = json_value_get_object(root);
    if (!obj) { json_value_free(root); return false; }

    JSON_Object *ap = json_object_get_object(obj, "wifi_ap");
    if (!ap) { json_value_free(root); return false; }

    const char *s = json_object_get_string(ap, "password");
    if (s && password && pw_len) strncpy(password, s, pw_len - 1);

    double d = json_object_get_number(ap, "channel");
    if (channel) *channel = (d > 0 && d <= 13) ? (uint8_t)d : WIFI_AP_DEFAULT_CHANNEL;

    d = json_object_get_number(ap, "max_connections");
    if (max_conn) *max_conn = (d > 0 && d <= 10) ? (uint8_t)d : WIFI_AP_DEFAULT_MAX_CONN;

    json_value_free(root);
    return true;
}

/* 读取顶层 wifi_enabled；字段缺失或文件不存在时默认 true（向后兼容）。 */
static bool load_wifi_enabled(void)
{
    JSON_Value *root = json_parse_file("/spiffs/wifi_ap.json");
    if (!root) return true;
    JSON_Object *obj = json_value_get_object(root);
    bool en = true;
    if (obj) {
        JSON_Value *v = json_object_get_value(obj, "wifi_enabled");
        if (v && json_value_get_type(v) == JSONBoolean)
            en = (json_object_get_boolean(obj, "wifi_enabled") == 1);
    }
    json_value_free(root);
    return en;
}

static void apply_lock(void)
{
    if (!s_apply_mtx) {
        s_apply_mtx = xSemaphoreCreateMutex();
    }
    if (s_apply_mtx) {
        xSemaphoreTake(s_apply_mtx, portMAX_DELAY);
    }
}

static void apply_unlock(void)
{
    if (s_apply_mtx) {
        xSemaphoreGive(s_apply_mtx);
    }
}

/* 从 wifi_ap.json 装入 STA 凭据并写入驱动，不发起连接。
 * 必须在 esp_wifi_start() 之前调用，以便 WIFI_EVENT_STA_START 能立刻连接。 */
static void sta_prepare_from_storage(void)
{
    char sta_ssid[33] = {0};
    char sta_pw[65] = {0};
    bool sta_en = false;
    wifi_sta_config_load(sta_ssid, sizeof(sta_ssid), sta_pw, sizeof(sta_pw), &sta_en);
    s_sta_enabled = (sta_en && sta_ssid[0]);
    if (!s_sta_enabled) {
        return;
    }
    wifi_config_t sta_cfg = {0};
    strncpy((char *)sta_cfg.sta.ssid, sta_ssid, sizeof(sta_cfg.sta.ssid) - 1);
    strncpy((char *)sta_cfg.sta.password, sta_pw, sizeof(sta_cfg.sta.password) - 1);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "STA set_config: %s", esp_err_to_name(err));
    }
}

static void sta_connect_if_enabled(void)
{
    if (!s_sta_enabled || !s_wifi_enabled) {
        return;
    }
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "STA connect: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "WiFi STA connecting");
}

/* ---- public API ---- */
esp_err_t wifi_ap_init(void)
{
    if (s_initialized) {
        ESP_LOGW(TAG, "already initialized");
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = ESP_OK;
    s_ap_event_grp = xEventGroupCreate();
    if (!s_ap_event_grp) return ESP_ERR_NO_MEM;
    if (!s_apply_mtx) {
        s_apply_mtx = xSemaphoreCreateMutex();
        if (!s_apply_mtx) {
            vEventGroupDelete(s_ap_event_grp);
            s_ap_event_grp = NULL;
            return ESP_ERR_NO_MEM;
        }
    }

    /* 1. Load config (SPIFFS may not be mounted yet — use defaults) */
    char ssid[33]     = {0};
    char password[65] = WIFI_AP_DEFAULT_PASSWORD;
    uint8_t channel   = WIFI_AP_DEFAULT_CHANNEL;
    uint8_t max_conn  = WIFI_AP_DEFAULT_MAX_CONN;
    generate_ap_ssid(ssid, sizeof(ssid));
    load_ap_settings_from_file(password, sizeof(password), &channel, &max_conn);

    /* 2. Create AP + STA netifs */
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (!s_ap_netif) {
        ESP_LOGE(TAG, "esp_netif_create_default_wifi_ap failed");
        goto fail;
    }
    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (!s_sta_netif) {
        ESP_LOGE(TAG, "esp_netif_create_default_wifi_sta failed");
        goto fail;
    }
    wifi_ap_apply_hostname(s_ap_netif);
    wifi_ap_apply_hostname(s_sta_netif);

    /* 3. Set static IP for AP interface */
    esp_netif_dhcps_stop(s_ap_netif);
    esp_netif_ip_info_t ipinfo = {0};
    ipinfo.ip.addr      = ipaddr_addr(WIFI_AP_IP);
    ipinfo.netmask.addr = ipaddr_addr(WIFI_AP_NETMASK);
    ipinfo.gw.addr      = ipaddr_addr(WIFI_AP_GATEWAY);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(s_ap_netif, &ipinfo));
    esp_netif_dhcps_start(s_ap_netif);

    /* 4. WiFi init */
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
        goto fail;
    }

    /* 5. Register event handler */
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "event_handler_register: %s", esp_err_to_name(err));
        goto fail;
    }
    /* Additional STA got-IP handler — only sets the connected flag. The
     * net_route_mgr handler for the same event also runs (multiple handlers
     * per event are allowed). */
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &sta_got_ip_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ip event_handler_register: %s", esp_err_to_name(err));
        goto fail;
    }

    /* 6. Set mode + config */
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_mode: %s", esp_err_to_name(err));
        goto fail;
    }

    wifi_config_t ap_cfg = {0};
    strncpy((char *)ap_cfg.ap.ssid, ssid, sizeof(ap_cfg.ap.ssid) - 1);
    strncpy((char *)ap_cfg.ap.password, password, sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.channel         = channel;
    ap_cfg.ap.max_connection  = max_conn;
    ap_cfg.ap.authmode        = (password[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.ssid_hidden     = 0;

    err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_config: %s", esp_err_to_name(err));
        goto fail;
    }

    /* 7. Start — only when wifi_enabled; otherwise keep stack ready but radio off */
    s_wifi_enabled = load_wifi_enabled();
    sta_prepare_from_storage();
    if (s_wifi_enabled) {
        err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
            goto fail;
        }
        sta_connect_if_enabled();
    } else {
        ESP_LOGW(TAG, "WiFi disabled by config (wifi_enabled=false); radio not started");
    }

    s_initialized = true;
    ESP_LOGI(TAG, "WiFi AP initializing: SSID=%s channel=%d max_conn=%d", ssid, channel, max_conn);
    return ESP_OK;

fail:
    if (s_ap_netif) {
        esp_netif_destroy(s_ap_netif);
        s_ap_netif = NULL;
    }
    if (s_sta_netif) {
        esp_netif_destroy(s_sta_netif);
        s_sta_netif = NULL;
    }
    if (s_ap_event_grp) {
        vEventGroupDelete(s_ap_event_grp);
        s_ap_event_grp = NULL;
    }
    return err ? err : ESP_FAIL;
}

esp_err_t wifi_ap_deinit(void)
{
    if (!s_initialized) return ESP_OK;

    esp_wifi_stop();
    esp_wifi_deinit();
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_cb);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, &sta_got_ip_cb);

    if (s_ap_netif) {
        esp_netif_destroy(s_ap_netif);
        s_ap_netif = NULL;
    }
    if (s_sta_netif) {
        esp_netif_destroy(s_sta_netif);
        s_sta_netif = NULL;
    }
    s_sta_connected = false;
    s_sta_enabled = false;
    if (s_ap_event_grp) {
        vEventGroupDelete(s_ap_event_grp);
        s_ap_event_grp = NULL;
    }
    s_initialized = false;
    ESP_LOGI(TAG, "deinitialized");
    return ESP_OK;
}

bool wifi_ap_is_started(void)
{
    if (!s_ap_event_grp) return false;
    return (xEventGroupGetBits(s_ap_event_grp) & BIT_AP_STARTED) != 0;
}

esp_netif_t *wifi_ap_get_netif(void)
{
    return s_ap_netif;
}

esp_err_t wifi_ap_apply_hostname(esp_netif_t *netif)
{
    if (!netif) {
        return ESP_ERR_INVALID_ARG;
    }
    char ssid[33] = {0};
    generate_ap_ssid(ssid, sizeof(ssid));
    if (!ssid[0]) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_netif_set_hostname(netif, ssid);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set hostname '%s' failed: %s", ssid, esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "hostname=%s", ssid);
    return ESP_OK;
}

esp_err_t wifi_ap_config_load(char *ssid, size_t ssid_len,
                              char *password, size_t pw_len,
                              uint8_t *channel, uint8_t *max_conn)
{
    if (ssid && ssid_len) generate_ap_ssid(ssid, ssid_len);
    if (password && pw_len) password[0] = '\0';
    if (channel) *channel = WIFI_AP_DEFAULT_CHANNEL;
    if (max_conn) *max_conn = WIFI_AP_DEFAULT_MAX_CONN;

    if (!load_ap_settings_from_file(password, pw_len, channel, max_conn)) {
        ESP_LOGW(TAG, "config file missing, using defaults");
    }
    return ESP_OK;
}

/* Parameters carried into the deferred reapply task. */
typedef struct {
    char    password[65];
    uint8_t channel;
    uint8_t max_conn;
} ap_reapply_args_t;

static void ap_reapply_task(void *arg)
{
    ap_reapply_args_t *a = (ap_reapply_args_t *)arg;
    /* Give the caller (HTTP handler) time to flush its response over the
     * current AP association before we tear it down. */
    vTaskDelay(pdMS_TO_TICKS(500));

    apply_lock();
    esp_wifi_stop();

    char ssid[33] = {0};
    generate_ap_ssid(ssid, sizeof(ssid));

    wifi_config_t ap_cfg = {0};
    strncpy((char *)ap_cfg.ap.ssid,     ssid,        sizeof(ap_cfg.ap.ssid)     - 1);
    strncpy((char *)ap_cfg.ap.password, a->password, sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.channel        = a->channel;
    ap_cfg.ap.max_connection = a->max_conn;
    ap_cfg.ap.authmode       = (a->password[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.ssid_hidden    = 0;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "deferred esp_wifi_set_config: %s", esp_err_to_name(err));
        goto done;
    }
    if (!s_wifi_enabled) {
        ESP_LOGW(TAG, "ap_reapply: WiFi disabled, config saved but radio left off");
        goto done;
    }
    /* start 前装入 STA，避免 AP 停电台后丢失上行；STA_START 也会再连一次。 */
    sta_prepare_from_storage();
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "deferred esp_wifi_start: %s", esp_err_to_name(err));
        goto done;
    }
    sta_connect_if_enabled();
    ESP_LOGI(TAG, "WiFi AP config applied: SSID=%s channel=%d", ssid, a->channel);

done:
    apply_unlock();
    free(a);
    vTaskDelete(NULL);
}

esp_err_t wifi_ap_config_save(const char *password,
                              uint8_t channel, uint8_t max_conn)
{
    char old_pw[65] = {0};
    uint8_t old_ch = WIFI_AP_DEFAULT_CHANNEL;
    uint8_t old_max = WIFI_AP_DEFAULT_MAX_CONN;
    bool had_old = load_ap_settings_from_file(old_pw, sizeof(old_pw), &old_ch, &old_max);
    bool pw_changed = (password && password[0] && strcmp(old_pw, password) != 0);
    bool ap_radio_changed = !had_old || old_ch != channel || old_max != max_conn || pw_changed;

    /* Read existing file so we PRESERVE the wifi_sta section (and any other
     * siblings) instead of clobbering them with a fresh object. */
    JSON_Value *root = json_parse_file("/spiffs/wifi_ap.json");
    if (!root) root = json_value_init_object();
    if (!root) return ESP_ERR_NO_MEM;

    JSON_Object *obj = json_value_get_object(root);
    if (!obj) { json_value_free(root); return ESP_FAIL; }

    JSON_Object *ap = json_object_get_object(obj, "wifi_ap");
    if (!ap) {
        json_object_set_value(obj, "wifi_ap", json_value_init_object());
        ap = json_object_get_object(obj, "wifi_ap");
    }

    json_object_remove(ap, "ssid");
    if (password && password[0]) json_object_set_string(ap, "password", password);
    json_object_set_number(ap, "channel", channel);
    json_object_set_number(ap, "max_connections", max_conn);

    JSON_Status s = json_serialize_to_file(root, "/spiffs/wifi_ap.json");
    json_value_free(root);
    if (s != JSONSuccess) {
        ESP_LOGE(TAG, "failed to write wifi_ap.json");
        return ESP_FAIL;
    }

    if (!ap_radio_changed) {
        ESP_LOGI(TAG, "AP config unchanged, skip radio reapply");
        return ESP_OK;
    }

    /* Defer the AP stop/start so the calling HTTP handler can flush its
     * response back to the browser before the association is killed. */
    ap_reapply_args_t *args = calloc(1, sizeof(*args));
    if (!args) return ESP_ERR_NO_MEM;
    if (password) strncpy(args->password, password, sizeof(args->password) - 1);
    args->channel  = channel;
    args->max_conn = max_conn;

    if (xTaskCreatePinnedToCore(ap_reapply_task, "ap_reapply", 4096, args, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        free(args);
        ESP_LOGE(TAG, "failed to spawn ap_reapply task");
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool wifi_is_enabled(void)
{
    return s_wifi_enabled;
}

esp_err_t wifi_set_enabled(bool en, bool persist)
{
    /* 1. Persist first (read-modify-write to preserve other sections). */
    if (persist) {
        JSON_Value *root = json_parse_file("/spiffs/wifi_ap.json");
        if (!root) root = json_value_init_object();
        if (root) {
            JSON_Object *obj = json_value_get_object(root);
            if (obj) {
                json_object_set_boolean(obj, "wifi_enabled", en ? 1 : 0);
                if (json_serialize_to_file(root, "/spiffs/wifi_ap.json") != JSONSuccess)
                    ESP_LOGE(TAG, "failed to persist wifi_enabled");
            }
            json_value_free(root);
        }
    }

    /* 2. No-op if already in the target radio state. */
    if (en == s_wifi_enabled) return ESP_OK;

    /* 3. If the stack isn't up yet, just record intent (init will honor it). */
    if (!s_initialized) { s_wifi_enabled = en; return ESP_OK; }

    if (en) {
        s_wifi_enabled = true;   /* set before start so disconnect cb won't bail early */
        sta_prepare_from_storage();
        esp_err_t err = esp_wifi_start();
        if (err != ESP_OK) {
            s_wifi_enabled = false;   /* rollback on failure */
            ESP_LOGE(TAG, "wifi_set_enabled start: %s", esp_err_to_name(err));
            return err;
        }
        sta_connect_if_enabled();
        ESP_LOGI(TAG, "WiFi enabled (radio started)");
    } else {
        /* Clear flags BEFORE stop so the disconnect callback won't reconnect. */
        s_wifi_enabled = false;
        s_sta_enabled  = false;
        esp_wifi_stop();
        s_sta_connected = false;
        ESP_LOGI(TAG, "WiFi disabled (radio stopped)");
    }
    return ESP_OK;
}

/* ==================== STA (station) uplink ==================== */

esp_netif_t *wifi_sta_get_netif(void)
{
    return s_sta_netif;
}

bool wifi_sta_is_connected(void)
{
    return s_sta_connected;
}

bool wifi_sta_get_info(char *ssid, size_t ssid_len, char *ip, size_t ip_len, int *rssi)
{
    if (ssid && ssid_len) ssid[0] = '\0';
    if (ip && ip_len) ip[0] = '\0';
    if (rssi) *rssi = 0;
    if (!s_sta_connected) return false;

    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        if (ssid && ssid_len) strncpy(ssid, (const char *)ap.ssid, ssid_len - 1);
        if (rssi) *rssi = ap.rssi;
    }
    if (ip && ip_len && s_sta_netif) {
        esp_netif_ip_info_t ipi;
        if (esp_netif_get_ip_info(s_sta_netif, &ipi) == ESP_OK) {
            esp_ip4addr_ntoa(&ipi.ip, ip, ip_len);
        }
    }
    return true;
}

esp_err_t wifi_sta_config_load(char *ssid, size_t ssid_len,
                               char *password, size_t pw_len, bool *enabled)
{
    if (ssid && ssid_len)         ssid[0]     = '\0';
    if (password && pw_len)       password[0] = '\0';
    if (enabled)                  *enabled    = false;

    JSON_Value *root = json_parse_file("/spiffs/wifi_ap.json");
    if (!root) return ESP_OK;   /* no file -> defaults */

    JSON_Object *obj = json_value_get_object(root);
    JSON_Object *sta = obj ? json_object_get_object(obj, "wifi_sta") : NULL;
    if (sta) {
        const char *s = json_object_get_string(sta, "ssid");
        if (s && ssid && ssid_len) strncpy(ssid, s, ssid_len - 1);

        s = json_object_get_string(sta, "password");
        if (s && password && pw_len) strncpy(password, s, pw_len - 1);

        if (enabled) *enabled = json_object_get_boolean(sta, "enabled") == 1;
    }

    json_value_free(root);
    return ESP_OK;
}

/* Parameters carried into the deferred STA reapply task. */
typedef struct {
    char ssid[33];
    char password[65];
    bool enabled;
} sta_reapply_args_t;

static void sta_reapply_task(void *arg)
{
    sta_reapply_args_t *a = (sta_reapply_args_t *)arg;
    /* Let the HTTP handler flush its response before we tear the link down. */
    vTaskDelay(pdMS_TO_TICKS(500));

    apply_lock();

    /* 以刚写入的 wifi_ap.json 为准：控制台只启用 STA、不改 ssid/密码时，
     * 请求里 password（有时连 ssid）为空，不能用空字段覆盖已存凭据。 */
    char ssid[33] = {0};
    char password[65] = {0};
    bool enabled = false;
    wifi_sta_config_load(ssid, sizeof(ssid), password, sizeof(password), &enabled);
    if (!ssid[0] && a->ssid[0]) {
        strncpy(ssid, a->ssid, sizeof(ssid) - 1);
    }
    if (!password[0] && a->password[0]) {
        strncpy(password, a->password, sizeof(password) - 1);
    }
    if (a->enabled) {
        enabled = true;
    }

    s_sta_connected = false;
    /* 先禁止自动重连，避免 disconnect 回调抢先 connect 导致 set_config 失败。 */
    s_sta_enabled = false;
    esp_wifi_disconnect();

    if (enabled && ssid[0]) {
        wifi_config_t sta_cfg = {0};
        (void)esp_wifi_get_config(WIFI_IF_STA, &sta_cfg);
        strncpy((char *)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid) - 1);
        if (password[0]) {
            strncpy((char *)sta_cfg.sta.password, password, sizeof(sta_cfg.sta.password) - 1);
        }
        esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "deferred STA set_config: %s", esp_err_to_name(err));
            goto done;
        }
        s_sta_enabled = true;
        if (!s_wifi_enabled) {
            ESP_LOGW(TAG, "STA config saved; WiFi radio off");
            goto done;
        }
        err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "deferred STA start: %s", esp_err_to_name(err));
            goto done;
        }
        err = esp_wifi_connect();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "deferred STA connect: %s", esp_err_to_name(err));
            goto done;
        }
        ESP_LOGI(TAG, "WiFi STA config applied: SSID=%s", ssid);
    } else {
        ESP_LOGI(TAG, "WiFi STA disabled");
    }

done:
    apply_unlock();
    free(a);
    vTaskDelete(NULL);
}

esp_err_t wifi_sta_config_save(const char *ssid, const char *password, bool enabled)
{
    /* Read existing file so we PRESERVE the wifi_ap section and, when the new
     * password is empty, the previously stored STA password. */
    JSON_Value *root = json_parse_file("/spiffs/wifi_ap.json");
    if (!root) root = json_value_init_object();
    if (!root) return ESP_ERR_NO_MEM;

    JSON_Object *obj = json_value_get_object(root);
    if (!obj) { json_value_free(root); return ESP_FAIL; }

    JSON_Object *sta = json_object_get_object(obj, "wifi_sta");
    if (!sta) {
        json_object_set_value(obj, "wifi_sta", json_value_init_object());
        sta = json_object_get_object(obj, "wifi_sta");
    }

    /* Stored password, used for the reconnect when the new arg is empty. */
    char eff_pw[65] = {0};
    const char *stored_pw = sta ? json_object_get_string(sta, "password") : NULL;
    if (stored_pw) strncpy(eff_pw, stored_pw, sizeof(eff_pw) - 1);

    json_object_set_boolean(sta, "enabled", enabled ? 1 : 0);
    if (ssid && ssid[0]) json_object_set_string(sta, "ssid", ssid);
    if (password && password[0]) {
        json_object_set_string(sta, "password", password);
        strncpy(eff_pw, password, sizeof(eff_pw) - 1);
        eff_pw[sizeof(eff_pw) - 1] = '\0';
    }

    JSON_Status s = json_serialize_to_file(root, "/spiffs/wifi_ap.json");
    json_value_free(root);
    if (s != JSONSuccess) {
        ESP_LOGE(TAG, "failed to write wifi_ap.json (sta)");
        return ESP_FAIL;
    }

    /* 落盘后再回读，请求省略的 ssid/密码用文件里的已存值填充。 */
    sta_reapply_args_t *args = calloc(1, sizeof(*args));
    if (!args) return ESP_ERR_NO_MEM;
    wifi_sta_config_load(args->ssid, sizeof(args->ssid),
                         args->password, sizeof(args->password),
                         NULL);
    if (!args->ssid[0] && ssid && ssid[0]) {
        strncpy(args->ssid, ssid, sizeof(args->ssid) - 1);
    }
    if (!args->password[0] && eff_pw[0]) {
        strncpy(args->password, eff_pw, sizeof(args->password) - 1);
    }
    args->enabled = enabled;

    if (xTaskCreatePinnedToCore(sta_reapply_task, "sta_reapply", 4096, args, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        free(args);
        ESP_LOGE(TAG, "failed to spawn sta_reapply task");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_scan(wifi_scan_entry_t *out, uint16_t *count, uint16_t max)
{
    if (count) *count = 0;
    if (!out || !count || max == 0) return ESP_ERR_INVALID_ARG;

    wifi_scan_config_t sc = {0};   /* scan all */
    esp_err_t e = esp_wifi_scan_start(&sc, true);  /* blocking */
    if (e != ESP_OK) return e;

    uint16_t num = 0;
    esp_wifi_scan_get_ap_num(&num);
    if (num > max) num = max;
    if (num == 0) {
        esp_wifi_clear_ap_list();
        return ESP_OK;
    }

    wifi_ap_record_t *recs = calloc(num, sizeof(wifi_ap_record_t));
    if (!recs) return ESP_ERR_NO_MEM;

    uint16_t got = num;
    e = esp_wifi_scan_get_ap_records(&got, recs);
    if (e == ESP_OK) {
        for (uint16_t i = 0; i < got && i < max; i++) {
            strncpy(out[i].ssid, (const char *)recs[i].ssid, sizeof(out[i].ssid) - 1);
            out[i].ssid[sizeof(out[i].ssid) - 1] = '\0';
            out[i].rssi     = recs[i].rssi;
            out[i].channel  = recs[i].primary;
            out[i].authmode = recs[i].authmode;
        }
        *count = (got < max) ? got : max;
    }
    free(recs);
    return e;
}
