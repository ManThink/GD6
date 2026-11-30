#include "web_server.h"

#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <ctype.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>

#include "esp_log.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_spiffs.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_eth.h"
#include "lwip/ip_addr.h"

#include "parson.h"

#include "ethernet_w5500.h"
#include "wifi_ap.h"
#include "pkt_fwd.h"
#include "cellular_4g.h"
#include "net_route_mgr.h"
#include "mqtt_bridge.h"
#include "mqtt_bridge_config.h"
#include "sx1302_selftest.h"
#include "auth.h"
#include "sys_log.h"
#include "ota_update.h"
#include "config_rpc.h"
#include "uplink_driver.h"
#include "basicstation.h"
#include "remote_config.h"
#include "remote_config_settings.h"
#include "esp_wireguard.h"

static const char *TAG = "web";

static httpd_handle_t s_server = NULL;

/* 从 "Authorization: Bearer <token>" 头校验 token。 */
static bool web_check_auth(httpd_req_t *req)
{
    char hdr[80];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) != ESP_OK) return false;
    if (strncmp(hdr, "Bearer ", 7) != 0) return false;
    return auth_check_token(hdr + 7);
}

/* 受保护 handler 首行使用：未授权直接回 401 并返回。 */
#define WEB_AUTH_GUARD(req) do { \
    if (!web_check_auth(req)) { \
        httpd_resp_set_status((req), "401 Unauthorized"); \
        httpd_resp_set_type((req), "application/json"); \
        httpd_resp_send((req), "{\"error\":\"unauthorized\"}", HTTPD_RESP_USE_STRLEN); \
        return ESP_OK; \
    } \
} while (0)

/* ---- helpers ---- */

static esp_err_t send_json(httpd_req_t *req, const char *json, int status)
{
    httpd_resp_set_status(req,
        status == 200 ? "200 OK" :
        status == 400 ? "400 Bad Request" :
        status == 401 ? "401 Unauthorized" : "500 Internal Server Error");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, strlen(json));
    return ESP_OK;
}

/* ---- 文件系统(/spiffs)管理 ---- */
#define FS_UPLOAD_MAX_BYTES (1024 * 1024)   /* 单文件 1 MB 上限 */
#define FS_UPLOAD_TMP_NAME  ".upload.tmp"
#define FS_UPLOAD_TMP       "/spiffs/" FS_UPLOAD_TMP_NAME
#define FS_FREE_MARGIN      (16 * 1024)     /* SPIFFS 无法用满,预留余量 */

/* 上传串行化标志:固定临时文件名不允许并发覆盖。
 * 依赖 esp_http_server 默认单任务顺序处理请求(check-then-set 之间不会被抢占);
 * volatile 仅防编译器重排,非线程安全的原子互斥。若将来启用多 worker 需改用 atomic。 */
static volatile bool s_fs_upload_busy = false;

/* 原地百分号解码(RFC 3986 的 %XX)。malformed 返回 false。 */
static bool fs_url_decode(char *s)
{
    char *o = s;
    for (char *p = s; *p; p++) {
        if (*p == '%') {
            if (!isxdigit((unsigned char)p[1]) || !isxdigit((unsigned char)p[2])) return false;
            char h[3] = { p[1], p[2], 0 };
            *o++ = (char)strtol(h, NULL, 16);
            p += 2;
        } else {
            *o++ = *p;
        }
    }
    *o = '\0';
    return true;
}

/* 校验上传相对路径并拼成 /spiffs/<rel>。成功返回 true。
 * 约束:非空、长度<=30(CONFIG_SPIFFS_OBJ_NAME_LEN=32,对象名为 "/"+rel+"\0")、
 *       无前导/尾部斜杠、无 ".."、无 "//"、字符仅 [A-Za-z0-9._/-]。 */
static bool fs_validate_relpath(const char *rel, char *out, size_t outlen)
{
    size_t n = strlen(rel);
    if (n == 0 || n > 30) return false;
    if (rel[0] == '/' || rel[n - 1] == '/') return false;  /* 尾部斜杠 → 无效 SPIFFS 对象名 */
    if (strstr(rel, "..")) return false;
    if (strstr(rel, "//")) return false;
    for (size_t i = 0; i < n; i++) {
        char c = rel[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == '/';
        if (!ok) return false;
    }
    int w = snprintf(out, outlen, "/spiffs/%s", rel);
    return w > 0 && (size_t)w < outlen;
}

static char *read_body(httpd_req_t *req)
{
    int total = req->content_len;
    if (total <= 0 || total > 4096) return NULL;
    char *buf = malloc(total + 1);
    if (!buf) return NULL;
    int received = httpd_req_recv(req, buf, total);
    if (received <= 0) { free(buf); return NULL; }
    buf[received] = '\0';
    return buf;
}

static const char *get_content_type(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (strcmp(ext, ".html") == 0) return "text/html; charset=utf-8";
    if (strcmp(ext, ".css")  == 0) return "text/css";
    if (strcmp(ext, ".js")   == 0) return "application/javascript";
    if (strcmp(ext, ".json") == 0) return "application/json";
    if (strcmp(ext, ".ico")  == 0) return "image/x-icon";
    if (strcmp(ext, ".svg")  == 0) return "image/svg+xml";
    return "application/octet-stream";
}

/* ---- static file handler ---- */
static esp_err_t static_handler(httpd_req_t *req)
{
    const char *uri = req->uri;
    if (strcmp(uri, "/") == 0) uri = "/index.html";

    /* Build path: /spiffs/web/<uri> */
    char path[128];
    int n = snprintf(path, sizeof(path), "/spiffs/web%s", uri);
    if (n < 0 || n >= (int)sizeof(path)) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    /* Prevent directory traversal */
    if (strstr(uri, "..") || strstr(uri, "//")) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, get_content_type(path));
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=3600");

    char buf[512];
    size_t nread;
    while ((nread = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, nread) != ESP_OK) break;
    }
    httpd_resp_send_chunk(req, NULL, 0);
    fclose(f);
    return ESP_OK;
}

/* ---- GET /api/status ---- */
static esp_err_t api_status_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL;
    int status = 500;
    config_rpc_get("status", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- GET /api/device/info ---- (公开接口，无鉴权；仅返回非敏感基础设备信息) ---- */
static esp_err_t api_device_info_get(httpd_req_t *req)
{
    JSON_Value *res = json_value_init_object();
    if (!res) { httpd_resp_send_500(req); return ESP_FAIL; }
    JSON_Object *o = json_value_get_object(res);

    const char *model      = "GD6";
    const char *gateway_id = "";
    const char *region     = "CN470";
    uplink_driver_t drv    = UPLINK_PKTFWD;
    JSON_Value *gc = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (gc) {
        JSON_Object *gco = json_value_get_object(gc);
        if (gco) {
            drv = uplink_driver_parse(json_object_get_string(gco, "uplink_driver"));
            JSON_Object *gw = json_object_get_object(gco, "gateway_conf");
            if (gw) {
                const char *m = json_object_get_string(gw, "model");
                const char *g = json_object_get_string(gw, "gateway_ID");
                const char *r = json_object_get_string(gw, "region");
                if (m && m[0]) model = m;
                if (g)         gateway_id = g;
                if (r && r[0]) region = r;
            }
        }
    }

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_ETH);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    ota_info_t fwinfo;
    memset(&fwinfo, 0, sizeof(fwinfo));
    (void)ota_get_info(&fwinfo);

    int64_t uptime_s = esp_timer_get_time() / 1000000LL;
    if (uptime_s < 0) uptime_s = 0;

    bool ok =
        json_object_set_string(o, "model", model) == JSONSuccess &&
        json_object_set_string(o, "gateway_id", gateway_id) == JSONSuccess &&
        json_object_set_string(o, "mac", mac_str) == JSONSuccess &&
        json_object_set_string(o, "firmware", fwinfo.version) == JSONSuccess &&
        json_object_set_string(o, "build_date", fwinfo.build_date) == JSONSuccess &&
        json_object_set_string(o, "chip_model", "ESP32-S3") == JSONSuccess &&
        json_object_set_string(o, "region", region) == JSONSuccess &&
        json_object_set_string(o, "driver", uplink_driver_str(drv)) == JSONSuccess &&
        json_object_set_number(o, "uptime_seconds", (double)uptime_s) == JSONSuccess &&
        json_object_set_string(o, "sdk_version", esp_get_idf_version()) == JSONSuccess;

    if (gc) json_value_free(gc);
    if (!ok) {
        json_value_free(res);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}


/* ---- GET /api/ntp ---- 薄包装 ---- */
static esp_err_t api_ntp_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("ntp", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- PUT /api/ntp ---- 薄包装 ---- */
static esp_err_t api_ntp_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("ntp", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- GET /api/ethernet ---- 薄包装 ---- */
static esp_err_t api_ethernet_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("ethernet", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- PUT /api/ethernet ---- 薄包装 ---- */
static esp_err_t api_ethernet_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("ethernet", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- POST /api/ethernet/power ---- body: {"action":"on"|"off"|"cycle"} ---- */
static esp_err_t api_ethernet_power_post(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }

    JSON_Value *in = json_parse_string(body);
    free(body);
    if (!in) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON"); return ESP_FAIL; }

    JSON_Object *j = json_value_get_object(in);
    const char *action = json_object_get_string(j, "action");

    char *resp = NULL;
    int status = 500;
    if (action && strcmp(action, "on") == 0) {
        config_rpc_set("ethernet", "{\"power_on\":true}", &resp, &status);
        json_value_free(in);
        if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
        send_json(req, resp, status);
        free(resp);
        return ESP_OK;
    }
    if (action && strcmp(action, "off") == 0) {
        config_rpc_set("ethernet", "{\"power_on\":false}", &resp, &status);
        json_value_free(in);
        if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
        send_json(req, resp, status);
        free(resp);
        return ESP_OK;
    }
    if (!action || strcmp(action, "cycle") != 0) {
        json_value_free(in);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "action must be on|off|cycle");
        return ESP_FAIL;
    }

    esp_err_t lock_err = ethernet_w5500_operation_begin();
    if (lock_err != ESP_OK) {
        json_value_free(in);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    net_route_mgr_set_eth_netif(NULL);
    esp_err_t err = ethernet_w5500_power_cycle();
    bool on = ethernet_w5500_power_is_on();
    net_route_mgr_set_eth_netif(err == ESP_OK && on ? ethernet_w5500_get_netif() : NULL);
    ethernet_w5500_operation_end();
    json_value_free(in);
    ESP_LOGI(TAG, "POST /api/ethernet/power action=cycle -> power_on=%d (%s)",
             on, esp_err_to_name(err));

    JSON_Value *res = json_value_init_object();
    JSON_Object *o = json_value_get_object(res);
    json_object_set_boolean(o, "power_on", on);
    if (err != ESP_OK) {
        json_object_set_string(o, "error", esp_err_to_name(err));
    }
    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, err == ESP_OK ? 200 : 500);
    json_free_serialized_string(js);
    return ESP_OK;
}

static const char *authmode_str(int m) {
    switch (m) {
        case WIFI_AUTH_OPEN:           return "open";
        case WIFI_AUTH_WEP:            return "wep";
        case WIFI_AUTH_WPA_PSK:        return "wpa";
        case WIFI_AUTH_WPA2_PSK:       return "wpa2";
        case WIFI_AUTH_WPA_WPA2_PSK:   return "wpa/wpa2";
        case WIFI_AUTH_WPA3_PSK:       return "wpa3";
        case WIFI_AUTH_WPA2_WPA3_PSK:  return "wpa2/wpa3";
        default:                       return "secured";
    }
}

/* ---- GET /api/wifi/scan ---- */
static esp_err_t api_wifi_scan_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    wifi_scan_entry_t list[20];
    uint16_t n = 0;
    esp_err_t e = wifi_scan(list, &n, 20);

    JSON_Value *res = json_value_init_object();
    JSON_Object *o = json_value_get_object(res);
    JSON_Value *arr_v = json_value_init_array();
    JSON_Array *arr = json_value_get_array(arr_v);
    if (e == ESP_OK) {
        for (uint16_t i = 0; i < n; i++) {
            JSON_Value *it = json_value_init_object();
            JSON_Object *io = json_value_get_object(it);
            json_object_set_string(io, "ssid", list[i].ssid);
            json_object_set_number(io, "rssi", list[i].rssi);
            json_object_set_number(io, "channel", list[i].channel);
            json_object_set_string(io, "authmode", authmode_str(list[i].authmode));
            json_array_append_value(arr, it);
        }
    }
    json_object_set_value(o, "networks", arr_v);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, e == ESP_OK ? 200 : 500);
    json_free_serialized_string(js);
    return ESP_OK;
}

/* ---- GET /api/wifi ---- 薄包装 ---- */
static esp_err_t api_wifi_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("wifi", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- PUT /api/wifi ---- 薄包装 ---- */
static esp_err_t api_wifi_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("wifi", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- GET /api/lora ---- 薄包装 ---- */
static esp_err_t api_lora_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("lora", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- PUT /api/lora ---- 薄包装 ---- */
static esp_err_t api_lora_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("lora", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- GET /api/station ---- 薄包装（凭据脱敏在 config_rpc）---- */
static esp_err_t api_station_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("station", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- PUT /api/station ---- 薄包装 ---- */
static esp_err_t api_station_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("station", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- GET /api/cellular ----
 * Secret-bearing fields (password, pin) are NOT returned in plaintext; only a
 * boolean *_set companion is returned so the UI can show "configured / not
 * configured" without re-exposing credentials to anyone able to reach the API.
 * On PUT, empty string means "leave existing value untouched"; an explicit
 * non-empty value replaces it. */
static esp_err_t api_cellular_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("cellular", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- PUT /api/cellular ---- 薄包装 ---- */
static esp_err_t api_cellular_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("cellular", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ---- GET /api/cellular/status ---- */

static esp_err_t api_cellular_status_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL;
    int status = 500;
    config_rpc_get("cellular_status", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

/* ===========================================================================
 * MQTT bridge API
 *
 * GET    /api/mqtt_bridge         - return config (password is hidden, only
 *                                   a password_set bool is returned)
 * PUT    /api/mqtt_bridge         - merge & save config, apply (restart bridge
 *                                   and pkt_fwd if needed)
 * GET    /api/mqtt_bridge/status  - runtime status + counters
 * POST   /api/mqtt_bridge/cert?kind=ca|cert|key  - upload PEM to SPIFFS
 * DELETE /api/mqtt_bridge/cert?kind=ca|cert|key  - remove PEM from SPIFFS
 * ========================================================================== */

static const char *cert_path_for_kind(const char *kind)
{
    if (!kind) return NULL;
    if (strcmp(kind, "ca")   == 0) return MQTT_BRIDGE_CA_PATH;
    if (strcmp(kind, "cert") == 0) return MQTT_BRIDGE_CLIENT_CRT_PATH;
    if (strcmp(kind, "key")  == 0) return MQTT_BRIDGE_CLIENT_KEY_PATH;
    return NULL;
}

static esp_err_t api_mqtt_bridge_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("mqtt_bridge", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

static esp_err_t api_mqtt_bridge_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("mqtt_bridge", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

static esp_err_t api_mqtt_bridge_status_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL;
    int status = 500;
    config_rpc_get("mqtt_bridge_status", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

static esp_err_t api_wireguard_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("wireguard", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

static esp_err_t api_wireguard_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    char *resp = NULL; int status = 500;
    config_rpc_set("wireguard", body, &resp, &status);
    free(body);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

static esp_err_t api_wireguard_status_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *resp = NULL; int status = 500;
    config_rpc_get("wireguard_status", &resp, &status);
    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);
    return ESP_OK;
}

static esp_err_t api_wireguard_keygen_post(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char priv[ESP_WIREGUARD_KEY_B64_LEN + 1];
    char pub[ESP_WIREGUARD_KEY_B64_LEN + 1];
    if (!esp_wireguard_generate_keypair(priv, pub)) {
        send_json(req, "{\"error\":\"keygen failed\"}", 500);
        return ESP_OK;
    }

    JSON_Value *res = json_value_init_object();
    if (!res) {
        memset(priv, 0, sizeof(priv));
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    JSON_Object *o = json_value_get_object(res);
    json_object_set_string(o, "private_key", priv);
    json_object_set_string(o, "public_key", pub);
    char *js = json_serialize_to_string(res);
    json_value_free(res);
    volatile char *vp = priv;
    for (size_t i = 0; i < sizeof(priv); i++) vp[i] = 0;

    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}


/* Extract a query param value into out (NUL-terminated). Returns ESP_OK iff
 * the query string contained the key. */
static esp_err_t get_query_param(httpd_req_t *req, const char *key,
                                 char *out, size_t out_sz)
{
    size_t qlen = httpd_req_get_url_query_len(req);
    if (qlen == 0 || qlen > 256) return ESP_FAIL;
    char qbuf[260];
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) return ESP_FAIL;
    return httpd_query_key_value(qbuf, key, out, out_sz);
}

/* PEM upload. Body is the raw PEM bytes (Content-Type ignored). Max 16 KB
 * which covers any sane CA + intermediates. */
#define CERT_MAX_BYTES (16 * 1024)
static esp_err_t api_mqtt_bridge_cert_post(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char kind[8] = {0};
    if (get_query_param(req, "kind", kind, sizeof(kind)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ?kind=ca|cert|key"); return ESP_FAIL;
    }
    const char *path = cert_path_for_kind(kind);
    if (!path) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid kind"); return ESP_FAIL; }

    int total = req->content_len;
    if (total <= 0 || total > CERT_MAX_BYTES) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad content length"); return ESP_FAIL;
    }

    /* Stream body to a temp file, rename on success so a half-uploaded PEM
     * doesn't replace a working one. */
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { httpd_resp_send_500(req); return ESP_FAIL; }

    char chunk[1024];
    int  remaining = total;
    while (remaining > 0) {
        int want = remaining > (int)sizeof(chunk) ? (int)sizeof(chunk) : remaining;
        int got  = httpd_req_recv(req, chunk, want);
        if (got <= 0) {
            fclose(f); remove(tmp);
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }
        if (fwrite(chunk, 1, got, f) != (size_t)got) {
            fclose(f); remove(tmp);
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }
        remaining -= got;
    }
    fclose(f);

    /* SPIFFS rename: remove target first if present. */
    remove(path);
    if (rename(tmp, path) != 0) {
        remove(tmp);
        httpd_resp_send_500(req); return ESP_FAIL;
    }

    /* Tell the bridge to reload (only relevant if currently connected with TLS). */
    mqtt_bridge_apply_config();

    send_json(req, "{\"uploaded\":true}", 200);
    return ESP_OK;
}

static esp_err_t api_mqtt_bridge_cert_delete(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char kind[8] = {0};
    if (get_query_param(req, "kind", kind, sizeof(kind)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ?kind=ca|cert|key"); return ESP_FAIL;
    }
    const char *path = cert_path_for_kind(kind);
    if (!path) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid kind"); return ESP_FAIL; }

    remove(path);  /* idempotent: no error if already absent */
    mqtt_bridge_apply_config();
    send_json(req, "{\"deleted\":true}", 200);
    return ESP_OK;
}

/* ==========================================================================
 * 远程配置通道自身设置 API（不经 config_rpc，防自锁）
 *   GET/PUT /api/remote_config         - 设置（密码脱敏）
 *   GET     /api/remote_config/status  - 运行时状态
 *   POST/DELETE /api/remote_config/cert?kind=ca|cert|key - TLS PEM
 * ========================================================================== */

static const char *remote_cfg_cert_path_for_kind(const char *kind)
{
    if (!kind) return NULL;
    if (strcmp(kind, "ca")   == 0) return REMOTE_CONFIG_CA_PATH;
    if (strcmp(kind, "cert") == 0) return REMOTE_CONFIG_CLIENT_CRT_PATH;
    if (strcmp(kind, "key")  == 0) return REMOTE_CONFIG_CLIENT_KEY_PATH;
    return NULL;
}

static esp_err_t api_remote_config_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    remote_config_settings_t cfg;
    remote_config_settings_load(&cfg);

    struct stat stbuf;
    bool ca_present   = (stat(REMOTE_CONFIG_CA_PATH,         &stbuf) == 0);
    bool cert_present = (stat(REMOTE_CONFIG_CLIENT_CRT_PATH, &stbuf) == 0);
    bool key_present  = (stat(REMOTE_CONFIG_CLIENT_KEY_PATH, &stbuf) == 0);

    JSON_Value  *res = json_value_init_object();
    JSON_Object *o   = json_value_get_object(res);
    json_object_set_boolean(o, "enabled",       cfg.enabled);
    json_object_set_string (o, "broker_uri",    cfg.broker_uri);
    json_object_set_string (o, "client_id",     cfg.client_id);
    json_object_set_string (o, "username",      cfg.username);
    json_object_set_boolean(o, "password_set",  cfg.password[0] != '\0');
    json_object_set_number (o, "qos",           cfg.qos);
    json_object_set_number (o, "keepalive",     cfg.keepalive);
    json_object_set_boolean(o, "clean_session", cfg.clean_session);
    json_object_set_string (o, "topic_req",     cfg.topic_req);
    json_object_set_string (o, "topic_resp",    cfg.topic_resp);

    json_object_set_value(o, "tls", json_value_init_object());
    JSON_Object *tls = json_object_get_object(o, "tls");
    json_object_set_boolean(tls, "use_bundle",   cfg.tls.use_bundle);
    json_object_set_boolean(tls, "client_auth",  cfg.tls.client_auth);
    json_object_set_boolean(tls, "ca_present",   ca_present);
    json_object_set_boolean(tls, "cert_present", cert_present);
    json_object_set_boolean(tls, "key_present",  key_present);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

static esp_err_t api_remote_config_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    JSON_Value *in = json_parse_string(body);
    free(body);
    if (!in) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON"); return ESP_FAIL; }
    JSON_Object *j = json_value_get_object(in);

    remote_config_settings_t cur;
    remote_config_settings_load(&cur);
    remote_config_settings_t next = cur;

    const char *s_;
    if (json_object_get_value(j, "enabled"))       next.enabled       = json_object_get_boolean(j, "enabled");
    if (json_object_get_value(j, "clean_session")) next.clean_session = json_object_get_boolean(j, "clean_session");
    if ((s_ = json_object_get_string(j, "broker_uri")))  { next.broker_uri[0] = '\0'; strncpy(next.broker_uri, s_, sizeof(next.broker_uri) - 1); }
    if ((s_ = json_object_get_string(j, "client_id")))   { next.client_id[0]  = '\0'; strncpy(next.client_id,  s_, sizeof(next.client_id)  - 1); }
    if ((s_ = json_object_get_string(j, "username")))    { next.username[0]   = '\0'; strncpy(next.username,   s_, sizeof(next.username)   - 1); }
    if ((s_ = json_object_get_string(j, "password")) && s_[0] != '\0') { next.password[0] = '\0'; strncpy(next.password, s_, sizeof(next.password) - 1); }
    if ((s_ = json_object_get_string(j, "topic_req")))   { next.topic_req[0]  = '\0'; strncpy(next.topic_req,  s_, sizeof(next.topic_req)  - 1); }
    if ((s_ = json_object_get_string(j, "topic_resp")))  { next.topic_resp[0] = '\0'; strncpy(next.topic_resp, s_, sizeof(next.topic_resp) - 1); }

    JSON_Value *v_q = json_object_get_value(j, "qos");
    if (v_q && json_value_get_type(v_q) == JSONNumber) { int q = (int)json_object_get_number(j, "qos"); if (q == 0 || q == 1) next.qos = q; }
    JSON_Value *v_ka = json_object_get_value(j, "keepalive");
    if (v_ka && json_value_get_type(v_ka) == JSONNumber) { int k = (int)json_object_get_number(j, "keepalive"); if (k >= 5 && k <= 3600) next.keepalive = k; }

    JSON_Object *tls = json_object_get_object(j, "tls");
    if (tls) {
        if (json_object_get_value(tls, "use_bundle"))  next.tls.use_bundle  = json_object_get_boolean(tls, "use_bundle");
        if (json_object_get_value(tls, "client_auth")) next.tls.client_auth = json_object_get_boolean(tls, "client_auth");
    }

    json_value_free(in);

    if (remote_config_settings_save(&next) != ESP_OK) {
        ESP_LOGE(TAG, "PUT /api/remote_config: save failed");
        httpd_resp_send_500(req); return ESP_FAIL;
    }
    esp_err_t apply_err = remote_config_apply_config();
    if (apply_err != ESP_OK) {
        ESP_LOGE(TAG, "PUT /api/remote_config: apply failed: %s",
                 esp_err_to_name(apply_err));
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    send_json(req, "{\"applied\":true}", 200);
    return ESP_OK;
}

static esp_err_t api_remote_config_status_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    remote_config_status_t st;
    remote_config_get_status(&st);

    JSON_Value  *res = json_value_init_object();
    JSON_Object *o   = json_value_get_object(res);
    json_object_set_boolean(o, "enabled",                st.enabled);
    json_object_set_boolean(o, "broker_connected",       st.broker_connected);
    json_object_set_string (o, "broker_uri",             st.broker_uri);
    json_object_set_string (o, "last_disconnect_reason", st.last_disconnect_reason);
    json_object_set_number (o, "uptime_s",               st.uptime_s);
    json_object_set_number (o, "rx_request_count",       st.rx_request_count);
    json_object_set_number (o, "tx_response_count",      st.tx_response_count);
    json_object_set_number (o, "auth_fail_count",        st.auth_fail_count);
    json_object_set_number (o, "last_request_ms",        (double)st.last_request_ms);
    json_object_set_string (o, "last_op",                st.last_op);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

static esp_err_t api_remote_config_cert_post(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char kind[8] = {0};
    if (get_query_param(req, "kind", kind, sizeof(kind)) != ESP_OK) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ?kind=ca|cert|key"); return ESP_FAIL; }
    const char *path = remote_cfg_cert_path_for_kind(kind);
    if (!path) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid kind"); return ESP_FAIL; }

    int total = req->content_len;
    if (total <= 0 || total > CERT_MAX_BYTES) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad content length"); return ESP_FAIL; }

    char tmp[72];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { httpd_resp_send_500(req); return ESP_FAIL; }
    char chunk[1024];
    int  remaining = total;
    while (remaining > 0) {
        int want = remaining > (int)sizeof(chunk) ? (int)sizeof(chunk) : remaining;
        int got  = httpd_req_recv(req, chunk, want);
        if (got <= 0) { fclose(f); remove(tmp); httpd_resp_send_500(req); return ESP_FAIL; }
        if (fwrite(chunk, 1, got, f) != (size_t)got) { fclose(f); remove(tmp); httpd_resp_send_500(req); return ESP_FAIL; }
        remaining -= got;
    }
    fclose(f);
    remove(path);
    if (rename(tmp, path) != 0) { remove(tmp); httpd_resp_send_500(req); return ESP_FAIL; }
    esp_err_t apply_err = remote_config_apply_config();
    if (apply_err != ESP_OK) {
        ESP_LOGE(TAG, "POST /api/remote_config/cert: apply failed: %s",
                 esp_err_to_name(apply_err));
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    send_json(req, "{\"uploaded\":true}", 200);
    return ESP_OK;
}

static esp_err_t api_remote_config_cert_delete(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char kind[8] = {0};
    if (get_query_param(req, "kind", kind, sizeof(kind)) != ESP_OK) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ?kind=ca|cert|key"); return ESP_FAIL; }
    const char *path = remote_cfg_cert_path_for_kind(kind);
    if (!path) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid kind"); return ESP_FAIL; }
    remove(path);  /* idempotent */
    esp_err_t apply_err = remote_config_apply_config();
    if (apply_err != ESP_OK) {
        ESP_LOGE(TAG, "DELETE /api/remote_config/cert: apply failed: %s",
                 esp_err_to_name(apply_err));
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    send_json(req, "{\"deleted\":true}", 200);
    return ESP_OK;
}

/* ---- POST /api/restart ---- 薄包装：核心在 config_rpc_restart ---- */
static esp_err_t api_restart_post(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }

    JSON_Value *in = json_parse_string(body);
    free(body);
    if (!in) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON"); return ESP_FAIL; }
    const char *type = json_object_get_string(json_value_get_object(in), "type");

    char *resp = NULL; int status = 500; bool reboot = false;
    config_rpc_restart(type, &resp, &status, &reboot);
    json_value_free(in);   /* 'type' points into 'in'; safe — freed only after the rpc call returns */

    if (!resp) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, resp, status);
    free(resp);

    /* type=system：响应已送达，给 esp-mqtt/httpd 留 flush 时间后重启。 */
    if (reboot) {
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    return ESP_OK;
}

/* ---- POST /api/login ---- {"password":"..."} → {token, expires_in} ---- */
static esp_err_t api_login_post(httpd_req_t *req)
{
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    JSON_Value *in = json_parse_string(body);
    free(body);
    if (!in) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON"); return ESP_FAIL; }

    const char *pw = json_object_get_string(json_value_get_object(in), "password");
    bool ok = pw && auth_verify_password(pw);
    if (!ok) {
        json_value_free(in);
        send_json(req, "{\"error\":\"invalid password\"}", 401);
        return ESP_OK;
    }
    char tok[AUTH_TOKEN_BUF_LEN];
    esp_err_t e = auth_issue_token(tok, sizeof(tok));
    json_value_free(in);
    if (e != ESP_OK) { httpd_resp_send_500(req); return ESP_FAIL; }

    JSON_Value *res = json_value_init_object();
    JSON_Object *o = json_value_get_object(res);
    json_object_set_string(o, "token", tok);
    json_object_set_number(o, "expires_in", 86400);
    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

/* ---- POST /api/logout ---- (无守卫；自身解析并失效 token) ---- */
static esp_err_t api_logout_post(httpd_req_t *req)
{
    char hdr[80];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) == ESP_OK &&
        strncmp(hdr, "Bearer ", 7) == 0) {
        auth_revoke_token(hdr + 7);
    }
    send_json(req, "{\"ok\":true}", 200);
    return ESP_OK;
}

/* ---- PUT /api/password ---- {"current_password","new_password"} ---- */
static esp_err_t api_password_put(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char *body = read_body(req);
    if (!body) { httpd_resp_send_500(req); return ESP_FAIL; }
    JSON_Value *in = json_parse_string(body);
    free(body);
    if (!in) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON"); return ESP_FAIL; }

    JSON_Object *j = json_value_get_object(in);
    const char *cur = json_object_get_string(j, "current_password");
    const char *nw  = json_object_get_string(j, "new_password");
    if (!cur || !auth_verify_password(cur)) {
        json_value_free(in);
        send_json(req, "{\"error\":\"current password incorrect\"}", 400);
        return ESP_OK;
    }
    if (!nw || strlen(nw) < 8) {
        json_value_free(in);
        send_json(req, "{\"error\":\"new password too short (min 8)\"}", 400);
        return ESP_OK;
    }
    esp_err_t e = auth_set_password(nw);
    json_value_free(in);
    if (e != ESP_OK) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, "{\"ok\":true}", 200);
    return ESP_OK;
}

/* ---- GET /api/auth/state ---- {"using_default":bool} ---- */
static esp_err_t api_auth_state_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    char buf[48];
    snprintf(buf, sizeof(buf), "{\"using_default\":%s}", auth_is_using_default() ? "true" : "false");
    send_json(req, buf, 200);
    return ESP_OK;
}

/* 日志级别字符 → 前端字符串。 */
static const char *log_level_str(char l)
{
    switch (l) {
        case 'E': return "ERR";
        case 'W': return "WARN";
        case 'D':
        case 'V': return "DEBUG";
        default:  return "INFO";
    }
}

/* 每次只序列化一条日志，避免把全部长 JSON 再复制成一个巨大的响应。 */
static char *log_entry_json(const sys_log_entry_t *entry)
{
    JSON_Value *value = json_value_init_object();
    if (!value) return NULL;
    JSON_Object *obj = json_value_get_object(value);
    char *result = NULL;
    if (json_object_set_number(obj, "seq", (double)entry->seq) == JSONSuccess &&
        json_object_set_number(obj, "ts_ms", (double)entry->ts_ms) == JSONSuccess &&
        json_object_set_string(obj, "local_time", entry->local_time) == JSONSuccess &&
        json_object_set_string(obj, "level", log_level_str(entry->level)) == JSONSuccess &&
        json_object_set_string(obj, "tag", entry->tag) == JSONSuccess &&
        json_object_set_string(obj, "msg", entry->msg) == JSONSuccess) {
        result = json_serialize_to_string(value);
    }
    json_value_free(value);
    return result;
}

/* ---- GET /api/logs?after=<seq>&max=<n> ---- */
static esp_err_t api_logs_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    uint32_t after = 0;
    size_t   max   = 100;
    char q[32];
    if (get_query_param(req, "after", q, sizeof(q)) == ESP_OK) after = (uint32_t)strtoul(q, NULL, 10);
    if (get_query_param(req, "max",   q, sizeof(q)) == ESP_OK) {
        long m = strtol(q, NULL, 10);
        if (m > 0 && m <= 200) max = (size_t)m;
    }

    const sys_log_entry_t **ents = malloc(sizeof(*ents) * max);
    if (!ents) { httpd_resp_send_500(req); return ESP_FAIL; }
    uint32_t last_seq = 0;
    size_t n = sys_log_read_after(after, max, ents, &last_seq);

    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send_chunk(req, "{\"entries\":[", strlen("{\"entries\":["));
    size_t bytes = 0;
    for (size_t i = 0; i < n && err == ESP_OK; i++) {
        /* 分页只在日志边界停止；即使首条超过页面预算，也完整发送。 */
        if (i && bytes + ents[i]->msg_len > 128 * 1024) break;
        char *js = log_entry_json(ents[i]);
        if (!js) { err = ESP_ERR_NO_MEM; break; }
        if (i) err = httpd_resp_send_chunk(req, ",", 1);
        if (err == ESP_OK) err = httpd_resp_send_chunk(req, js, strlen(js));
        json_free_serialized_string(js);
        bytes += ents[i]->msg_len;
        last_seq = ents[i]->seq;
    }
    if (err == ESP_OK) {
        char tail[48];
        int len = snprintf(tail, sizeof(tail), "],\"last_seq\":%lu}", (unsigned long)last_seq);
        err = httpd_resp_send_chunk(req, tail, len);
    }
    if (err == ESP_OK) err = httpd_resp_send_chunk(req, NULL, 0);
    sys_log_release(ents, n);
    free(ents);
    return err;
}

/* ---- DELETE /api/logs ---- */
static esp_err_t api_logs_delete(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    sys_log_clear();
    send_json(req, "{\"ok\":true}", 200);
    return ESP_OK;
}

/* ---- GET /api/logs/download ---- text/plain 全量导出 ---- */
static esp_err_t api_logs_download_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=system-logs.txt");

    size_t cap = 200;
    const sys_log_entry_t **ents = malloc(sizeof(*ents) * cap);
    if (!ents) { httpd_resp_send_500(req); return ESP_FAIL; }
    uint32_t last_seq = 0;
    size_t n = sys_log_read_after(0, cap, ents, &last_seq);
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < n && err == ESP_OK; i++) {
        char prefix[128];
        int len = snprintf(prefix, sizeof(prefix), "%s%s%s%lld [%s] %s: ",
                           ents[i]->local_time[0] ? "[" : "", ents[i]->local_time,
                           ents[i]->local_time[0] ? "] " : "",
                           (long long)ents[i]->ts_ms, log_level_str(ents[i]->level), ents[i]->tag);
        err = httpd_resp_send_chunk(req, prefix, len);
        if (err == ESP_OK) err = httpd_resp_send_chunk(req, ents[i]->msg, ents[i]->msg_len);
        if (err == ESP_OK) err = httpd_resp_send_chunk(req, "\n", 1);
    }
    if (err == ESP_OK) err = httpd_resp_send_chunk(req, NULL, 0);
    sys_log_release(ents, n);
    free(ents);
    return err;
}

/* ---- GET /api/fs ---- 列出 /spiffs 文件与用量 ---- */
static esp_err_t api_fs_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);

    JSON_Value  *res = json_value_init_object();
    JSON_Object *o   = json_value_get_object(res);

    size_t total = 0, used = 0;
    esp_spiffs_info("storage", &total, &used);
    size_t freeb = total > used ? total - used : 0;
    json_object_set_number(o, "total", (double)total);
    json_object_set_number(o, "used",  (double)used);
    json_object_set_number(o, "free",  (double)freeb);

    JSON_Value *arr_v = json_value_init_array();
    JSON_Array *arr   = json_value_get_array(arr_v);

    /* SPIFFS 是扁平文件系统:opendir("/spiffs") 直接返回所有文件,
     * d_name 已是去掉 /spiffs/ 前缀的相对路径(可含 '/',如 "web/app.js")。 */
    DIR *d = opendir("/spiffs");
    if (d) {
        struct dirent *e;
        char full[264];   /* "/spiffs/" + d_name[256] + NUL,满足编译器对 d_name 上限的推断 */
        while ((e = readdir(d)) != NULL) {
            if (e->d_type != DT_REG) continue;
            if (strcmp(e->d_name, FS_UPLOAD_TMP_NAME) == 0) continue;  /* 跳过上传临时文件 */
            JSON_Value  *fv = json_value_init_object();
            JSON_Object *fo = json_value_get_object(fv);
            json_object_set_string(fo, "path", e->d_name);
            struct stat st;
            snprintf(full, sizeof(full), "/spiffs/%s", e->d_name);
            json_object_set_number(fo, "size", (stat(full, &st) == 0) ? (double)st.st_size : 0);
            json_array_append_value(arr, fv);
        }
        closedir(d);
    }
    json_object_set_value(o, "files", arr_v);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

/* ---- POST /api/fs/upload?path=<相对路径> ---- body 为裸字节流 ---- */
static esp_err_t api_fs_upload_post(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);

    /* 并发保护:固定临时文件名,正在上传时拒绝第二个请求 */
    if (s_fs_upload_busy) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"error\":\"another upload in progress\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    /* 解析并校验目标路径 */
    char query[128], raw[64], dst[80];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "path", raw, sizeof(raw)) != ESP_OK) {
        send_json(req, "{\"error\":\"missing path\"}", 400);
        return ESP_OK;
    }
    if (!fs_url_decode(raw)) { send_json(req, "{\"error\":\"bad path encoding\"}", 400); return ESP_OK; }
    if (!fs_validate_relpath(raw, dst, sizeof(dst))) { send_json(req, "{\"error\":\"invalid path\"}", 400); return ESP_OK; }

    /* 大小与容量校验 */
    int total = req->content_len;
    if (total <= 0 || total > FS_UPLOAD_MAX_BYTES) {
        send_json(req, "{\"error\":\"bad content length\"}", 400);
        return ESP_OK;
    }
    size_t fstotal = 0, fsused = 0;
    esp_spiffs_info("storage", &fstotal, &fsused);
    size_t freeb = fstotal > fsused ? fstotal - fsused : 0;
    if ((size_t)total + FS_FREE_MARGIN > freeb) {
        send_json(req, "{\"error\":\"not enough space\"}", 400);
        return ESP_OK;
    }

    s_fs_upload_busy = true;

    /* 写到临时文件 */
    FILE *f = fopen(FS_UPLOAD_TMP, "wb");
    if (!f) { s_fs_upload_busy = false; send_json(req, "{\"error\":\"open temp failed\"}", 500); return ESP_OK; }

    char *chunk = malloc(4096);
    if (!chunk) { fclose(f); remove(FS_UPLOAD_TMP); s_fs_upload_busy = false; httpd_resp_send_500(req); return ESP_FAIL; }

    int remaining = total;
    bool fail = false;
    while (remaining > 0) {
        int want = remaining > 4096 ? 4096 : remaining;
        int got = httpd_req_recv(req, chunk, want);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;   /* 瞬时超时重试 */
        if (got <= 0) { fail = true; break; }
        if (fwrite(chunk, 1, got, f) != (size_t)got) { fail = true; break; }
        remaining -= got;
    }
    free(chunk);
    if (fclose(f) != 0) fail = true;   /* SPIFFS 在 fclose 时 flush 末块,失败说明落盘不完整 */

    if (fail) {
        remove(FS_UPLOAD_TMP);
        s_fs_upload_busy = false;
        send_json(req, "{\"error\":\"recv/write failed\"}", 500);
        return ESP_OK;
    }

    /* 原子落地:SPIFFS rename 不覆盖已存在项,故先 unlink 目标 */
    struct stat st;
    if (stat(dst, &st) == 0) unlink(dst);
    if (rename(FS_UPLOAD_TMP, dst) != 0) {
        remove(FS_UPLOAD_TMP);
        s_fs_upload_busy = false;
        send_json(req, "{\"error\":\"rename failed\"}", 500);
        return ESP_OK;
    }
    s_fs_upload_busy = false;

    JSON_Value  *res = json_value_init_object();
    JSON_Object *o   = json_value_get_object(res);
    json_object_set_boolean(o, "ok", true);
    json_object_set_string(o, "path", raw);
    json_object_set_number(o, "size", (double)total);
    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

/* ---- GET /api/firmware ---- */
static esp_err_t api_firmware_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    ota_info_t info;
    ota_get_info(&info);

    JSON_Value *res = json_value_init_object();
    JSON_Object *o = json_value_get_object(res);
    json_object_set_string(o, "version",           info.version);
    json_object_set_string(o, "build_date",        info.build_date);
    json_object_set_string(o, "idf_version",       info.idf_version);
    json_object_set_string(o, "running_partition", info.running_label);
    json_object_set_string(o, "next_partition",    info.next_label);
    json_object_set_number(o, "app_size",          (double)info.next_size);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

/* ---- POST /api/firmware/upload ---- body 为裸 .bin 字节流 ---- */
#define OTA_MAX_BYTES (0x2C0000)  /* = ota_x 分区大小 */
static esp_err_t api_firmware_upload_post(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    int total = req->content_len;
    if (total <= 0 || total > OTA_MAX_BYTES) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad content length");
        return ESP_FAIL;
    }

    ota_session_t *s = NULL;
    if (ota_begin(&s) != ESP_OK) {
        send_json(req, "{\"error\":\"ota begin failed\"}", 500);
        return ESP_OK;
    }

    char *chunk = malloc(4096);
    if (!chunk) { ota_abort_session(s); httpd_resp_send_500(req); return ESP_FAIL; }

    int remaining = total;
    while (remaining > 0) {
        int want = remaining > 4096 ? 4096 : remaining;
        int got = httpd_req_recv(req, chunk, want);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;  /* transient recv timeout: retry */
        if (got <= 0) {
            free(chunk); ota_abort_session(s);
            send_json(req, "{\"error\":\"recv failed\"}", 400);
            return ESP_OK;
        }
        if (ota_write(s, chunk, got) != ESP_OK) {
            free(chunk); ota_abort_session(s);
            send_json(req, "{\"error\":\"write failed\"}", 500);
            return ESP_OK;
        }
        remaining -= got;
    }
    free(chunk);

    char ver[32] = {0};
    if (ota_end_and_activate(s, ver, sizeof(ver)) != ESP_OK) {
        send_json(req, "{\"error\":\"image invalid or activation failed\"}", 400);
        return ESP_OK;
    }

    JSON_Value *res = json_value_init_object();
    JSON_Object *o = json_value_get_object(res);
    json_object_set_boolean(o, "ok", true);
    json_object_set_string(o, "version", ver);
    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

/* ---- URI handler registration helper ---- */
static esp_err_t register_handler(httpd_handle_t hd, const char *uri,
                                   httpd_method_t method, esp_err_t (*handler)(httpd_req_t *))
{
    httpd_uri_t u = {
        .uri      = uri,
        .method   = method,
        .handler  = handler,
        .user_ctx = NULL,
    };
    esp_err_t err = httpd_register_uri_handler(hd, &u);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register %s: %s", uri, esp_err_to_name(err));
    }
    return err;
}

/* ---- public API ---- */
esp_err_t web_server_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    /* MQTT bridge 配置会在请求处理链中同步 stop/start；ESP-IDF 默认的
     * 4096 字节栈无法容纳配置副本、JSON 处理和 MQTT client 初始化调用链。 */
    cfg.stack_size       = 8192;
    cfg.max_uri_handlers = 48;
    cfg.uri_match_fn     = httpd_uri_match_wildcard;
    /* Keep httpd's default max_open_sockets (7); CONFIG_LWIP_MAX_SOCKETS=16
     * leaves room for pkt_fwd (2 UDP) + mqtt_bridge (2 UDP + 1 TCP) alongside
     * it. Purge the least-recently-used connection instead of refusing new ones
     * when all slots are busy, so the page never wedges under the dashboard's
     * concurrent /api polling. */
    cfg.lru_purge_enable = true;

    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start: %s", esp_err_to_name(err));
        return err;
    }

    /* Register API handlers */
    register_handler(s_server, "/api/status",      HTTP_GET,  api_status_get);
    register_handler(s_server, "/api/device/info", HTTP_GET,  api_device_info_get);
    register_handler(s_server, "/api/ntp",      HTTP_GET,  api_ntp_get);
    register_handler(s_server, "/api/ntp",      HTTP_PUT,  api_ntp_put);
    register_handler(s_server, "/api/ethernet", HTTP_GET,  api_ethernet_get);
    register_handler(s_server, "/api/ethernet", HTTP_PUT,  api_ethernet_put);
    register_handler(s_server, "/api/ethernet/power", HTTP_POST, api_ethernet_power_post);
    register_handler(s_server, "/api/wifi",     HTTP_GET,  api_wifi_get);
    register_handler(s_server, "/api/wifi",     HTTP_PUT,  api_wifi_put);
    register_handler(s_server, "/api/wifi/scan", HTTP_GET, api_wifi_scan_get);
    register_handler(s_server, "/api/lora",     HTTP_GET,  api_lora_get);
    register_handler(s_server, "/api/lora",     HTTP_PUT,  api_lora_put);
    register_handler(s_server, "/api/station",  HTTP_GET,  api_station_get);
    register_handler(s_server, "/api/station",  HTTP_PUT,  api_station_put);
    register_handler(s_server, "/api/cellular", HTTP_GET,  api_cellular_get);
    register_handler(s_server, "/api/cellular", HTTP_PUT,  api_cellular_put);
    register_handler(s_server, "/api/cellular/status", HTTP_GET, api_cellular_status_get);
    register_handler(s_server, "/api/wireguard",        HTTP_GET,  api_wireguard_get);
    register_handler(s_server, "/api/wireguard",        HTTP_PUT,  api_wireguard_put);
    register_handler(s_server, "/api/wireguard/status", HTTP_GET,  api_wireguard_status_get);
    register_handler(s_server, "/api/wireguard/keygen", HTTP_POST, api_wireguard_keygen_post);
    register_handler(s_server, "/api/mqtt_bridge",        HTTP_GET,    api_mqtt_bridge_get);
    register_handler(s_server, "/api/mqtt_bridge",        HTTP_PUT,    api_mqtt_bridge_put);
    register_handler(s_server, "/api/mqtt_bridge/status", HTTP_GET,    api_mqtt_bridge_status_get);
    register_handler(s_server, "/api/mqtt_bridge/cert",   HTTP_POST,   api_mqtt_bridge_cert_post);
    register_handler(s_server, "/api/mqtt_bridge/cert",   HTTP_DELETE, api_mqtt_bridge_cert_delete);
    register_handler(s_server, "/api/remote_config",        HTTP_GET,    api_remote_config_get);
    register_handler(s_server, "/api/remote_config",        HTTP_PUT,    api_remote_config_put);
    register_handler(s_server, "/api/remote_config/status", HTTP_GET,    api_remote_config_status_get);
    register_handler(s_server, "/api/remote_config/cert",   HTTP_POST,   api_remote_config_cert_post);
    register_handler(s_server, "/api/remote_config/cert",   HTTP_DELETE, api_remote_config_cert_delete);
    register_handler(s_server, "/api/restart",  HTTP_POST, api_restart_post);
    register_handler(s_server, "/api/login",         HTTP_POST,   api_login_post);
    register_handler(s_server, "/api/logout",        HTTP_POST,   api_logout_post);
    register_handler(s_server, "/api/password",      HTTP_PUT,    api_password_put);
    register_handler(s_server, "/api/auth/state",    HTTP_GET,    api_auth_state_get);
    register_handler(s_server, "/api/logs",          HTTP_GET,    api_logs_get);
    register_handler(s_server, "/api/logs",          HTTP_DELETE, api_logs_delete);
    register_handler(s_server, "/api/logs/download", HTTP_GET,    api_logs_download_get);
    register_handler(s_server, "/api/firmware",        HTTP_GET,  api_firmware_get);
    register_handler(s_server, "/api/firmware/upload", HTTP_POST, api_firmware_upload_post);
    register_handler(s_server, "/api/fs",        HTTP_GET,  api_fs_get);
    register_handler(s_server, "/api/fs/upload", HTTP_POST, api_fs_upload_post);

    /* Register static file handler LAST so API handlers match first */
    err = register_handler(s_server, "/*", HTTP_GET, static_handler);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register static: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "HTTP server started on port %lu", (unsigned long)cfg.server_port);
    return ESP_OK;
}

esp_err_t web_server_stop(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
        ESP_LOGI(TAG, "HTTP server stopped");
    }
    return ESP_OK;
}
