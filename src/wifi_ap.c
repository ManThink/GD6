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
#include "wifi_desired_priv.h"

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
static volatile bool       s_defer_task_running = false;
static volatile bool       s_defer_valid    = false;
static wifi_apply_kind_t   s_defer_kind     = WIFI_PLAN_UNCHANGED;
static wifi_desired_state_t s_defer_state;

/* ---- Defaults (used when SPIFFS config is unavailable) ---- */
#define WIFI_AP_DEFAULT_SSID         "LGW-Config"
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
        ESP_LOGI(TAG, "Soft-AP started");
        xEventGroupSetBits(s_ap_event_grp, BIT_AP_STARTED);
        break;
    case WIFI_EVENT_AP_STOP:
        ESP_LOGI(TAG, "Soft-AP stopped");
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
    ESP_LOGE(TAG, "gateway_ID missing or invalid; using fallback Soft-AP SSID");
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

static void apply_from_state(const wifi_desired_state_t *st, wifi_apply_kind_t kind)
{
    char ssid[33] = {0};
    generate_ap_ssid(ssid, sizeof(ssid));

    if (kind == WIFI_PLAN_RF_OFF_DEFER) {
        s_wifi_enabled = false;
        s_sta_enabled = false;
        if (s_initialized) {
            esp_wifi_stop();
            s_sta_connected = false;
        }
        return;
    }

    if (kind == WIFI_PLAN_STA_NOW) {
        s_sta_connected = false;
        s_sta_enabled = false;
        if (s_initialized) {
            esp_wifi_disconnect();
        }
        if (st->sta_enabled && st->sta_ssid[0]) {
            wifi_config_t sta_cfg = {0};
            if (s_initialized) {
                (void)esp_wifi_get_config(WIFI_IF_STA, &sta_cfg);
            }
            strncpy((char *)sta_cfg.sta.ssid, st->sta_ssid, sizeof(sta_cfg.sta.ssid) - 1);
            if (st->sta_password[0]) {
                strncpy((char *)sta_cfg.sta.password, st->sta_password,
                        sizeof(sta_cfg.sta.password) - 1);
            }
            if (s_initialized) {
                esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "STA set_config: %s", esp_err_to_name(err));
                    return;
                }
            }
            s_sta_enabled = true;
            if (!s_wifi_enabled || !s_initialized) {
                ESP_LOGW(TAG, "STA 凭据已写入电台；Wi-Fi 射频未开");
                return;
            }
            esp_err_t err = esp_wifi_start();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "STA start: %s", esp_err_to_name(err));
                return;
            }
            err = esp_wifi_connect();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "STA connect: %s", esp_err_to_name(err));
                return;
            }
            ESP_LOGI(TAG, "STA apply SSID=%s", st->sta_ssid);
        } else {
            ESP_LOGI(TAG, "STA disabled");
        }
        return;
    }

    /* RF_ON_NOW / SOFTAP_DEFER：按完整期望态装 Soft-AP 与 STA */
    if (kind == WIFI_PLAN_SOFTAP_DEFER && s_initialized && s_wifi_enabled) {
        s_sta_enabled = false;
        esp_wifi_stop();
        s_sta_connected = false;
    }

    wifi_config_t ap_cfg = {0};
    strncpy((char *)ap_cfg.ap.ssid, ssid, sizeof(ap_cfg.ap.ssid) - 1);
    strncpy((char *)ap_cfg.ap.password, st->password, sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.channel = st->channel;
    ap_cfg.ap.max_connection = st->max_connections;
    ap_cfg.ap.authmode = (st->password[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.ssid_hidden = 0;
    if (s_initialized) {
        esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Soft-AP set_config: %s", esp_err_to_name(err));
        }
    }

    if (st->sta_enabled && st->sta_ssid[0]) {
        wifi_config_t sta_cfg = {0};
        if (s_initialized) {
            (void)esp_wifi_get_config(WIFI_IF_STA, &sta_cfg);
        }
        strncpy((char *)sta_cfg.sta.ssid, st->sta_ssid, sizeof(sta_cfg.sta.ssid) - 1);
        if (st->sta_password[0]) {
            strncpy((char *)sta_cfg.sta.password, st->sta_password,
                    sizeof(sta_cfg.sta.password) - 1);
        }
        if (s_initialized) {
            esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "STA set_config: %s", esp_err_to_name(err));
            }
        }
        s_sta_enabled = true;
    } else {
        s_sta_enabled = false;
    }

    s_wifi_enabled = st->rf_enabled;
    if (st->rf_enabled && s_initialized) {
        esp_err_t err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "wifi start: %s", esp_err_to_name(err));
            s_wifi_enabled = false;
            return;
        }
        sta_connect_if_enabled();
    }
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

    /* 协议栈拉起：不读期望态、不 start 电台。实现已存期望态由 wifi_desired_boot 完成。 */

    /* 1. Create AP + STA netifs */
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

    /* 6. Set APSTA mode；射频 start 与 Soft-AP 参数、STA 启用、STA 凭据由期望态执行完成。 */
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_mode: %s", esp_err_to_name(err));
        goto fail;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "WiFi stack ready (radio not started)");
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

bool wifi_is_enabled(void)
{
    return s_wifi_enabled;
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

void wifi_desired_capture_scene(wifi_desired_scene_t *scene)
{
    if (!scene) return;
    scene->stack_up = s_initialized;
    scene->softap_started = wifi_ap_is_started();
    scene->defer_pending = s_defer_task_running || s_defer_valid;
}

static void wifi_desired_exec_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(500));
    apply_lock();
    if (s_defer_valid) {
        wifi_apply_kind_t kind = s_defer_kind;
        wifi_desired_state_t st = s_defer_state;
        s_defer_valid = false;
        apply_from_state(&st, kind);
    }
    s_defer_task_running = false;
    apply_unlock();
    vTaskDelete(NULL);
}

esp_err_t wifi_desired_execute(const wifi_desired_state_t *state,
                               const wifi_desired_verdict_t *verdict)
{
    if (!state || !verdict) return ESP_ERR_INVALID_ARG;
    if (verdict->action == WIFI_VERDICT_IDLE) return ESP_OK;
    if (verdict->action == WIFI_VERDICT_FAIL) return ESP_FAIL;

    if (verdict->action == WIFI_VERDICT_APPLY_NOW) {
        apply_lock();
        if (verdict->defer_fate == WIFI_DEFER_REFRESH) {
            /* 槽内类别保持，只换成最新期望态；不重置到期点。 */
            if (s_defer_valid)
                s_defer_state = *state;
        } else if (verdict->defer_fate == WIFI_DEFER_CANCEL) {
            s_defer_valid = false;
        }
        apply_from_state(state, verdict->kind);
        apply_unlock();
        return ESP_OK;
    }

    if (verdict->action != WIFI_VERDICT_APPLY_DEFER)
        return ESP_ERR_INVALID_ARG;

    apply_lock();
    s_defer_state = *state;
    s_defer_kind = verdict->kind;
    s_defer_valid = true;
    bool need_task = !s_defer_task_running;
    if (need_task) s_defer_task_running = true;
    apply_unlock();

    if (!need_task) return ESP_OK;

    if (xTaskCreatePinnedToCore(wifi_desired_exec_task, "wifi_desired", 4096,
                                NULL, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        apply_lock();
        s_defer_task_running = false;
        s_defer_valid = false;
        apply_unlock();
        ESP_LOGE(TAG, "failed to schedule apply");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_desired_boot(void)
{
    esp_err_t err = wifi_ap_init();
    if (err != ESP_OK) return err;

    wifi_desired_state_t st;
    wifi_desired_load(&st);
    if (!st.rf_enabled) {
        s_wifi_enabled = false;
        ESP_LOGW(TAG, "Wi-Fi 射频在期望态里是关; radio not started");
        return ESP_OK;
    }

    /* 开机同步实现已存期望态，不推迟；空补丁提交不是开机入口。 */
    wifi_desired_verdict_t verdict = {
        .action = WIFI_VERDICT_APPLY_NOW,
        .kind = WIFI_PLAN_RF_ON_NOW,
    };
    return wifi_desired_execute(&st, &verdict);
}
