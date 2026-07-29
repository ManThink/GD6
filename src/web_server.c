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
    JSON_Value *root = json_value_init_object();
    JSON_Object *o = json_value_get_object(root);

    /* system */
    json_object_set_value(o, "system", json_value_init_object());
    JSON_Object *sys = json_object_get_object(o, "system");
    json_object_set_number(sys, "uptime_seconds", (double)(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000));
    json_object_set_number(sys, "free_heap", (double)esp_get_free_heap_size());
    json_object_set_number(sys, "total_heap", (double)heap_caps_get_total_size(MALLOC_CAP_DEFAULT));
    json_object_set_number(
        sys, "internal_free_heap",
        (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    json_object_set_number(
        sys, "internal_min_free_heap",
        (double)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    json_object_set_number(
        sys, "internal_largest_free_block",
        (double)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    json_object_set_string(sys, "chip_model", "ESP32-S3");
    json_object_set_string(sys, "sdk_version", esp_get_idf_version());
    {
        ota_info_t fwinfo;
        if (ota_get_info(&fwinfo) == ESP_OK) {
            json_object_set_string(sys, "firmware",   fwinfo.version);
            json_object_set_string(sys, "build_date", fwinfo.build_date);
        }
    }

    /* ethernet */
    json_object_set_value(o, "ethernet", json_value_init_object());
    JSON_Object *eth = json_object_get_object(o, "ethernet");
    bool eth_connected = ethernet_w5500_is_connected();
    json_object_set_boolean(eth, "connected", eth_connected);
    json_object_set_boolean(eth, "link_up", eth_connected);
    json_object_set_boolean(eth, "power_on", ethernet_w5500_power_is_on());

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_ETH);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    json_object_set_string(eth, "mac", mac_str);

    if (eth_connected) {
        esp_netif_ip_info_t ip_info;
        esp_netif_dns_info_t dns_main, dns_backup;
        bool is_dhcp;
        if (ethernet_w5500_get_ip_config(&ip_info, &dns_main, &dns_backup, &is_dhcp) == ESP_OK) {
            char buf[32];
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip_info.ip));
            json_object_set_string(eth, "ip", buf);
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip_info.netmask));
            json_object_set_string(eth, "netmask", buf);
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip_info.gw));
            json_object_set_string(eth, "gateway", buf);
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&dns_main.ip.u_addr.ip4));
            json_object_set_string(eth, "dns_main", buf);
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&dns_backup.ip.u_addr.ip4));
            json_object_set_string(eth, "dns_backup", buf);
            json_object_set_boolean(eth, "is_dhcp", is_dhcp);
        }
        int speed_mbps = 0; bool full_duplex = false;
        if (ethernet_w5500_get_link_info(&speed_mbps, &full_duplex) == ESP_OK) {
            char sbuf[8];
            snprintf(sbuf, sizeof(sbuf), "%dM", speed_mbps);
            json_object_set_string(eth, "speed",  sbuf);
            json_object_set_string(eth, "duplex", full_duplex ? "FULL" : "HALF");
        } else {
            json_object_set_string(eth, "speed",  "-");
            json_object_set_string(eth, "duplex", "-");
        }
    }

    /* wifi ap */
    json_object_set_value(o, "wifi_ap", json_value_init_object());
    JSON_Object *wifi_o = json_object_get_object(o, "wifi_ap");
    bool ap_started = wifi_ap_is_started();
    json_object_set_boolean(wifi_o, "started", ap_started);
    json_object_set_string(wifi_o, "ip", "192.168.4.1");
    if (ap_started) {
        char ssid[33] = {0}; uint8_t ch = 0;
        wifi_ap_config_load(ssid, sizeof(ssid), NULL, 0, &ch, NULL);
        json_object_set_string(wifi_o, "ssid", ssid);
        json_object_set_number(wifi_o, "channel", ch);

        /* count connected stations */
        wifi_sta_list_t sta_list = {0};
        esp_netif_t *ap_netif = wifi_ap_get_netif();
        if (ap_netif && esp_wifi_ap_get_sta_list(&sta_list) == ESP_OK) {
            json_object_set_number(wifi_o, "connected_stations", (double)sta_list.num);
        } else {
            json_object_set_number(wifi_o, "connected_stations", 0);
        }
    } else {
        json_object_set_string(wifi_o, "ssid", "-");
        json_object_set_number(wifi_o, "channel", 0);
        json_object_set_number(wifi_o, "connected_stations", 0);
    }

    /* wifi sta (uplink) */
    char st_ssid[33] = {0}, st_ip[16] = {0};
    int st_rssi = 0;
    bool st_conn = wifi_sta_get_info(st_ssid, sizeof(st_ssid), st_ip, sizeof(st_ip), &st_rssi);
    json_object_set_boolean(wifi_o, "sta_connected", st_conn);
    json_object_set_string(wifi_o, "sta_ssid", st_ssid);
    json_object_set_string(wifi_o, "sta_ip", st_ip);
    json_object_set_number(wifi_o, "sta_rssi", st_rssi);

    /* lora —— 状态按生效驱动（pktfwd / station）呈现 */
    json_object_set_value(o, "lora", json_value_init_object());
    JSON_Object *lora = json_object_get_object(o, "lora");
    uplink_driver_t drv = uplink_driver_get();
    bool is_station = (drv == UPLINK_STATION);
    json_object_set_string (lora, "driver",    uplink_driver_str(drv));   /* "pktfwd"/"station" */
    json_object_set_boolean(lora, "running",   is_station ? basicstation_is_running()   : pkt_fwd_is_running());
    json_object_set_boolean(lora, "connected", is_station ? basicstation_tc_connected() : pkt_fwd_is_running());
    /* Read server info from global_conf.json */
    JSON_Value *gc = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (gc) {
        JSON_Object *gco = json_value_get_object(gc);
        JSON_Object *gw = gco ? json_object_get_object(gco, "gateway_conf") : NULL;
        if (gw) {
            json_object_set_string(lora, "server_address", json_object_get_string(gw, "server_address"));
            json_object_set_number(lora, "serv_port_up", json_object_get_number(gw, "serv_port_up"));
            json_object_set_number(lora, "serv_port_down", json_object_get_number(gw, "serv_port_down"));
            json_object_set_string(lora, "gateway_id", json_object_get_string(gw, "gateway_ID"));
            /* region + model come from gateway_conf (operator-editable in global_conf.json) */
            const char *region = json_object_get_string(gw, "region");
            json_object_set_string(lora, "region", region ? region : "CN470");
            const char *model = json_object_get_string(gw, "model");
            json_object_set_string(sys, "model", model ? model : "GD6");
        }
        json_value_free(gc);
    }

    /* station 模式：server_address 显示实际连的 wss LNS 地址（/spiffs/tc.uri），
     * 覆盖上面从 global_conf.json 取的 pktfwd 用 server_address。 */
    if (is_station) {
        char uri[160] = {0};
        FILE *f = fopen("/spiffs/tc.uri", "r");
        if (f) {
            if (fgets(uri, sizeof(uri), f)) {
                uri[strcspn(uri, "\r\n")] = '\0';            /* 去换行 */
                size_t n = strlen(uri);
                while (n > 0 && (uri[n-1] == ' ' || uri[n-1] == '\t')) uri[--n] = '\0';
            }
            fclose(f);
        }
        json_object_set_string(lora, "server_address", uri);  /* 读失败则空串 → 前端显示 — */
    }

    /* spiffs */
    json_object_set_value(o, "spiffs", json_value_init_object());
    JSON_Object *sp = json_object_get_object(o, "spiffs");
    size_t total = 0, used = 0;
    esp_spiffs_info("storage", &total, &used);
    json_object_set_number(sp, "total_bytes", (double)total);
    json_object_set_number(sp, "used_bytes", (double)used);

    char *json_str = json_serialize_to_string(root);
    json_value_free(root);
    if (!json_str) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, json_str, 200);
    json_free_serialized_string(json_str);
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
static const char *sim_state_str(cell_sim_state_t v)
{
    switch (v) {
        case CELL_SIM_ABSENT:       return "absent";
        case CELL_SIM_PIN_REQUIRED: return "pin_required";
        case CELL_SIM_READY:        return "ready";
        case CELL_SIM_ERROR:        return "error";
        default:                    return "unknown";
    }
}
static const char *reg_state_str(cell_reg_state_t v)
{
    switch (v) {
        case CELL_REG_NOT_REGISTERED: return "not_registered";
        case CELL_REG_SEARCHING:      return "searching";
        case CELL_REG_DENIED:         return "denied";
        case CELL_REG_HOME:           return "home";
        case CELL_REG_ROAMING:        return "roaming";
        default:                      return "unknown";
    }
}
static const char *act_str(cell_access_tech_t v)
{
    switch (v) {
        case CELL_ACT_GSM:   return "GSM";
        case CELL_ACT_UTRAN: return "UMTS";
        case CELL_ACT_LTE:   return "LTE";
        default:             return "unknown";
    }
}

static esp_err_t api_cellular_status_get(httpd_req_t *req)
{
    WEB_AUTH_GUARD(req);
    cell_status_t st;
    cellular_4g_get_status(&st);

    JSON_Value  *res  = json_value_init_object();
    JSON_Object *robj = json_value_get_object(res);

    json_object_set_boolean(robj, "modem_present", st.modem_present);
    json_object_set_string (robj, "sim_state",     sim_state_str(st.sim_state));
    json_object_set_string (robj, "reg_state",     reg_state_str(st.reg_state));
    json_object_set_number (robj, "rssi_dbm",      st.rssi_dbm);
    json_object_set_number (robj, "csq_raw",       st.csq_raw);
    json_object_set_number (robj, "signal_bars",   cellular_csq_to_bars(st.csq_raw));
    json_object_set_number (robj, "ber",           st.ber);
    json_object_set_string (robj, "operator",      st.operator_name);
    json_object_set_string (robj, "access_tech",   act_str(st.access_tech));
    json_object_set_string (robj, "imei",          st.imei);
    json_object_set_string (robj, "iccid",         st.iccid);
    json_object_set_string (robj, "apn_active",    st.apn_active);
    json_object_set_boolean(robj, "ppp_connected", st.ppp_connected);

    char ip[16] = "", nm[16] = "", gw[16] = "";
    if (st.ip_info.ip.addr) {
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&st.ip_info.ip));
        snprintf(nm, sizeof(nm), IPSTR, IP2STR(&st.ip_info.netmask));
        snprintf(gw, sizeof(gw), IPSTR, IP2STR(&st.ip_info.gw));
    }
    json_object_set_string(robj, "ip",      ip);
    json_object_set_string(robj, "netmask", nm);
    json_object_set_string(robj, "gateway", gw);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
}

/* ==========================================================================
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
    mqtt_bridge_status_t st;
    mqtt_bridge_get_status(&st);

    JSON_Value  *res = json_value_init_object();
    JSON_Object *o   = json_value_get_object(res);
    json_object_set_boolean(o, "enabled",                 st.enabled);
    json_object_set_boolean(o, "broker_connected",        st.broker_connected);
    json_object_set_string (o, "broker_uri",              st.broker_uri);
    json_object_set_string (o, "last_disconnect_reason",  st.last_disconnect_reason);
    json_object_set_number (o, "uptime_s",                st.uptime_s);
    json_object_set_number (o, "rx_uplink_count",         st.rx_uplink_count);
    json_object_set_number (o, "tx_publish_count",        st.tx_publish_count);
    json_object_set_number (o, "publish_error_count",     st.publish_error_count);
    json_object_set_number (o, "rx_subscribe_count",      st.rx_subscribe_count);
    json_object_set_number (o, "tx_pullresp_count",       st.tx_pullresp_count);
    /* JSON numbers are doubles; ms-since-boot fits exactly up to 2^53 (~285k years). */
    json_object_set_number (o, "last_uplink_ms",          (double)st.last_uplink_ms);
    json_object_set_number (o, "last_downlink_ms",        (double)st.last_downlink_ms);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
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
    remote_config_apply_config();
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
    remote_config_apply_config();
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
    remote_config_apply_config();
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

    sys_log_entry_t *ents = malloc(sizeof(sys_log_entry_t) * max);
    if (!ents) { httpd_resp_send_500(req); return ESP_FAIL; }
    uint32_t last_seq = 0;
    size_t n = sys_log_read_after(after, max, ents, &last_seq);

    JSON_Value *res = json_value_init_object();
    JSON_Object *o = json_value_get_object(res);
    JSON_Value *arr_v = json_value_init_array();
    JSON_Array *arr = json_value_get_array(arr_v);
    for (size_t i = 0; i < n; i++) {
        JSON_Value *it = json_value_init_object();
        JSON_Object *io = json_value_get_object(it);
        json_object_set_number(io, "seq",   (double)ents[i].seq);
        json_object_set_number(io, "ts_ms", (double)ents[i].ts_ms);
        json_object_set_string(io, "level", log_level_str(ents[i].level));
        json_object_set_string(io, "tag",   ents[i].tag);
        json_object_set_string(io, "msg",   ents[i].msg);
        json_array_append_value(arr, it);
    }
    free(ents);
    json_object_set_value(o, "entries", arr_v);
    json_object_set_number(o, "last_seq", (double)last_seq);

    char *js = json_serialize_to_string(res);
    json_value_free(res);
    if (!js) { httpd_resp_send_500(req); return ESP_FAIL; }
    send_json(req, js, 200);
    json_free_serialized_string(js);
    return ESP_OK;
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
    sys_log_entry_t *ents = malloc(sizeof(sys_log_entry_t) * cap);
    if (!ents) { httpd_resp_send_500(req); return ESP_FAIL; }
    uint32_t last_seq = 0;
    size_t n = sys_log_read_after(0, cap, ents, &last_seq);
    char line[300];
    for (size_t i = 0; i < n; i++) {
        int len = snprintf(line, sizeof(line), "%lld [%s] %s: %s\n",
                           (long long)ents[i].ts_ms, log_level_str(ents[i].level),
                           ents[i].tag, ents[i].msg);
        if (len >= (int)sizeof(line)) len = sizeof(line) - 1;  /* clamp: snprintf returns would-be length */
        if (len > 0) httpd_resp_send_chunk(req, line, len);
    }
    free(ents);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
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
    cfg.max_uri_handlers = 40;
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
    register_handler(s_server, "/api/status",   HTTP_GET,  api_status_get);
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
