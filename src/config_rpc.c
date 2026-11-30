#include "config_rpc.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_netif.h"
#include "esp_spiffs.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_wifi.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "parson.h"

#include "ethernet_w5500.h"
#include "wifi_ap.h"
#include "pkt_fwd.h"
#include "basicstation.h"
#include "cellular_4g.h"
#include "net_route_mgr.h"
#include "wireguard_config.h"
#include "wireguard_vpn.h"
#include "esp_wireguard.h"
#include "mqtt_bridge.h"
#include "mqtt_bridge_config.h"
#include "ota_update.h"
#include "sx1302_selftest.h"
#include "uplink_driver.h"
#include "wifi_desired.h"

static const char *TAG = "config_rpc";
static portMUX_TYPE s_pkt_fwd_restart_lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_pkt_fwd_restart_task = NULL;
static bool s_pkt_fwd_restart_creating = false;
static StaticSemaphore_t s_pkt_fwd_restart_mutex_storage;
static SemaphoreHandle_t s_pkt_fwd_restart_mutex;
static bool s_uplink_driver_reboot_pending;
static unsigned s_uplink_driver_change_in_progress;

/* ---- helpers ---- */

static inline bool json_has(JSON_Object *obj, const char *key) {
    return obj && json_object_get_value(obj, key) != NULL;
}

static JSON_Value *parse_eth_config_with_backup(void)
{
    JSON_Value *root = json_parse_file("/spiffs/eth_config.json");
    if (!root) {
        root = json_parse_file("/spiffs/eth_config.json.bak");
    }
    return root;
}

/*
 * SPIFFS 的 rename() 不覆盖现有目标，因此先把正式文件移到 .bak，再把
 * 完整落盘的 .tmp 提升为正式文件。第二次 rename 失败时恢复旧文件。
 */
static JSON_Status json_serialize_to_file_checked(const JSON_Value *value, const char *filename)
{
    char *serialized = json_serialize_to_string(value);
    if (!serialized) return JSONFailure;

    size_t path_size = strlen(filename) + sizeof(".tmp");
    char *tmp_path = malloc(path_size);
    char *backup_path = malloc(path_size);
    if (!tmp_path || !backup_path) {
        free(tmp_path);
        free(backup_path);
        json_free_serialized_string(serialized);
        return JSONFailure;
    }
    snprintf(tmp_path, path_size, "%s.tmp", filename);
    snprintf(backup_path, path_size, "%s.bak", filename);

    if (unlink(tmp_path) != 0 && errno != ENOENT) {
        free(tmp_path);
        free(backup_path);
        json_free_serialized_string(serialized);
        return JSONFailure;
    }

    struct stat st;
    bool target_exists = false;
    if (stat(filename, &st) == 0) {
        target_exists = true;
    } else if (errno != ENOENT) {
        free(tmp_path);
        free(backup_path);
        json_free_serialized_string(serialized);
        return JSONFailure;
    }

    if (target_exists) {
        if (unlink(backup_path) != 0 && errno != ENOENT) {
            free(tmp_path);
            free(backup_path);
            json_free_serialized_string(serialized);
            return JSONFailure;
        }
    } else {
        if (stat(backup_path, &st) == 0) {
            if (rename(backup_path, filename) != 0) {
                ESP_LOGE(TAG, "restore stale ethernet config failed: %s", strerror(errno));
                free(tmp_path);
                free(backup_path);
                json_free_serialized_string(serialized);
                return JSONFailure;
            }
        } else if (errno != ENOENT) {
            free(tmp_path);
            free(backup_path);
            json_free_serialized_string(serialized);
            return JSONFailure;
        }
    }

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        free(tmp_path);
        free(backup_path);
        json_free_serialized_string(serialized);
        return JSONFailure;
    }

    size_t length = strlen(serialized);
    bool write_failed = fwrite(serialized, 1, length, fp) != length;
    bool flush_failed = !write_failed && fflush(fp) != 0;
    bool sync_failed = !write_failed && !flush_failed && fsync(fileno(fp)) != 0;
    bool close_failed = fclose(fp) != 0;
    fp = NULL;

    if (write_failed || flush_failed || sync_failed || close_failed) {
        unlink(tmp_path);
        free(tmp_path);
        free(backup_path);
        json_free_serialized_string(serialized);
        return JSONFailure;
    }

    bool has_backup = false;
    if (rename(filename, backup_path) == 0) {
        has_backup = true;
    } else if (errno != ENOENT) {
        unlink(tmp_path);
        free(tmp_path);
        free(backup_path);
        json_free_serialized_string(serialized);
        return JSONFailure;
    }

    if (rename(tmp_path, filename) != 0) {
        if (has_backup && rename(backup_path, filename) != 0) {
            ESP_LOGE(TAG, "restore ethernet config failed: %s", strerror(errno));
        }
        unlink(tmp_path);
        free(tmp_path);
        free(backup_path);
        json_free_serialized_string(serialized);
        return JSONFailure;
    }

    if (has_backup && unlink(backup_path) != 0 && errno != ENOENT) {
        ESP_LOGW(TAG, "remove ethernet config backup failed: %s", strerror(errno));
    }

    free(tmp_path);
    free(backup_path);
    json_free_serialized_string(serialized);
    return JSONSuccess;
}

/* 序列化 body 到调用方可 free() 的堆串，释放 JSON_Value。成功 ESP_OK。 */
static esp_err_t respond(char **resp, int *status, int code, JSON_Value *body)
{
    char *s = json_serialize_to_string(body);
    json_value_free(body);
    if (!s) { *resp = NULL; *status = 500; return ESP_FAIL; }
    char *dup = strdup(s);
    json_free_serialized_string(s);
    if (!dup) { *resp = NULL; *status = 500; return ESP_FAIL; }
    *resp = dup;
    *status = code;
    return ESP_OK;
}

static esp_err_t respond_err(char **resp, int *status, int code, const char *msg)
{
    JSON_Value *v = json_value_init_object();
    if (!v) { *resp = NULL; *status = 500; return ESP_FAIL; }
    json_object_set_string(json_value_get_object(v), "error", msg);
    return respond(resp, status, code, v);
}

/* ---- pkt_fwd 后台重启（自 web_server.c 整体迁移）---- */

static esp_err_t ensure_pkt_fwd_restart_mutex(void)
{
    portENTER_CRITICAL(&s_pkt_fwd_restart_lock);
    if (s_pkt_fwd_restart_mutex == NULL) {
        s_pkt_fwd_restart_mutex =
            xSemaphoreCreateMutexStatic(&s_pkt_fwd_restart_mutex_storage);
    }
    SemaphoreHandle_t mutex = s_pkt_fwd_restart_mutex;
    portEXIT_CRITICAL(&s_pkt_fwd_restart_lock);
    configASSERT(mutex != NULL);
    return mutex != NULL ? ESP_OK : ESP_ERR_NO_MEM;
}

/* 驱动配置写盘期间以及冷重启真正发生前，任何热重启都必须被门禁。
 * 计数器使并发写请求中一个失败不会清掉另一个已成功请求的门禁。 */
static void begin_uplink_driver_change(void)
{
    portENTER_CRITICAL(&s_pkt_fwd_restart_lock);
    s_uplink_driver_change_in_progress++;
    portEXIT_CRITICAL(&s_pkt_fwd_restart_lock);
}

static void finish_uplink_driver_change(bool persisted)
{
    portENTER_CRITICAL(&s_pkt_fwd_restart_lock);
    configASSERT(s_uplink_driver_change_in_progress > 0);
    if (s_uplink_driver_change_in_progress > 0)
        s_uplink_driver_change_in_progress--;
    if (persisted)
        s_uplink_driver_reboot_pending = true;
    portEXIT_CRITICAL(&s_pkt_fwd_restart_lock);
}

static bool pkt_fwd_restart_allowed(void)
{
    portENTER_CRITICAL(&s_pkt_fwd_restart_lock);
    bool blocked = s_uplink_driver_reboot_pending ||
                   s_uplink_driver_change_in_progress != 0;
    portEXIT_CRITICAL(&s_pkt_fwd_restart_lock);

    /* persisted driver 只是期望态；冷切换窗口内仍可能是旧 BasicStation
     * 实例占用 SX1302，因此还要检查当前真实运行态。 */
    return !blocked &&
           !basicstation_is_running() &&
           uplink_driver_get() == UPLINK_PKTFWD;
}

/* 同步 RPC 与常驻 worker 共用本 helper，保证 SX1302 和 packet forwarder
 * 的完整 stop/wait/selftest/start 序列不会并发交错。 */
static esp_err_t pkt_fwd_restart_once(void)
{
    esp_err_t err = ensure_pkt_fwd_restart_mutex();
    if (err != ESP_OK)
        return err;

    BaseType_t taken =
        xSemaphoreTake(s_pkt_fwd_restart_mutex, portMAX_DELAY);
    configASSERT(taken == pdTRUE);
    if (taken != pdTRUE)
        return ESP_FAIL;

    if (!pkt_fwd_restart_allowed()) {
        err = ESP_ERR_INVALID_STATE;
        goto out;
    }

    if (pkt_fwd_is_running()) {
        err = pkt_fwd_stop();
        if (err != ESP_OK)
            goto out;
        err = pkt_fwd_wait_stopped(30000);
        if (err != ESP_OK)
            goto out;
    }

    /* lgw_start() 前必须硬复位 SX1302/SX1250，否则无法重入 STANDBY_RC。 */
    err = sx1302_selftest();
    if (err != ESP_OK)
        goto out;
    err = pkt_fwd_start();

out:
    {
        BaseType_t given = xSemaphoreGive(s_pkt_fwd_restart_mutex);
        configASSERT(given == pdTRUE);
        if (given != pdTRUE && err == ESP_OK)
            err = ESP_FAIL;
    }
    return err;
}

/* 后台任务常驻等待通知，失败后仍可由下一次配置请求再次唤醒。 */
static void pkt_fwd_restart_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        esp_err_t restart_err = pkt_fwd_restart_once();
        if (restart_err == ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "当前为 BasicStation 模式，忽略 packet forwarder 重启");
        } else if (restart_err != ESP_OK) {
            ESP_LOGE(TAG, "packet forwarder 重启失败：%s",
                     esp_err_to_name(restart_err));
        }
    }
}

esp_err_t config_rpc_schedule_pkt_fwd_restart(void)
{
    if (!pkt_fwd_restart_allowed())
        return ESP_ERR_INVALID_STATE;

    TaskHandle_t task = NULL;
    bool create_task = false;

    portENTER_CRITICAL(&s_pkt_fwd_restart_lock);
    if (s_pkt_fwd_restart_task != NULL) {
        task = s_pkt_fwd_restart_task;
    } else if (s_pkt_fwd_restart_creating) {
        portEXIT_CRITICAL(&s_pkt_fwd_restart_lock);
        ESP_LOGW(TAG, "pkt_fwd 重启 worker 正在创建");
        return ESP_ERR_INVALID_STATE;
    } else {
        s_pkt_fwd_restart_creating = true;
        create_task = true;
    }
    portEXIT_CRITICAL(&s_pkt_fwd_restart_lock);

    if (create_task) {
        BaseType_t ok = xTaskCreatePinnedToCore(pkt_fwd_restart_task,
            "pf_restart", 4096, NULL, 4,
            &task, tskNO_AFFINITY);
        portENTER_CRITICAL(&s_pkt_fwd_restart_lock);
        s_pkt_fwd_restart_creating = false;
        if (ok == pdPASS)
            s_pkt_fwd_restart_task = task;
        portEXIT_CRITICAL(&s_pkt_fwd_restart_lock);
        if (ok != pdPASS) {
            ESP_LOGE(TAG, "创建 packet forwarder 重启 worker 失败");
            return ESP_ERR_NO_MEM;
        }
    }

    if (task == NULL)
        return ESP_FAIL;
    if (xTaskNotifyGive(task) != pdPASS) {
        ESP_LOGE(TAG, "通知 pkt_fwd 重启任务失败");
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void reboot_task(void *arg)
{
    (void)arg;
    /* 留足时间让 HTTP 响应 flush 出去，再冷重启。 */
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

void config_rpc_schedule_reboot(void)
{
    if (xTaskCreatePinnedToCore(reboot_task, "cfg_reboot", 2048, NULL, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        ESP_LOGE(TAG, "failed to spawn reboot task");
    }
}

/* ---- restart ---- */

esp_err_t config_rpc_restart(const char *type, char **resp, int *status, bool *reboot_after_send)
{
    if (reboot_after_send) *reboot_after_send = false;

    if (type && strcmp(type, "lora") == 0) {
        esp_err_t restart_err = pkt_fwd_restart_once();
        if (restart_err != ESP_OK) {
            ESP_LOGE(TAG, "同步 LoRa 重启失败：%s",
                     esp_err_to_name(restart_err));
            return respond_err(
                resp, status, 500,
                restart_err == ESP_ERR_INVALID_STATE
                    ? "当前上行驱动不是 packet forwarder"
                    : "LoRa 重启失败");
        }
        JSON_Value *r = json_value_init_object();
        json_object_set_boolean(json_value_get_object(r), "restarted", true);
        return respond(resp, status, 200, r);
    }
    if (type && strcmp(type, "system") == 0) {
        if (reboot_after_send) *reboot_after_send = true;
        JSON_Value *r = json_value_init_object();
        json_object_set_boolean(json_value_get_object(r), "restarting", true);
        return respond(resp, status, 200, r);
    }
    return respond_err(resp, status, 400, "unknown type");
}

/* ===== ntp ===== */

static esp_err_t cr_ntp_get(char **resp, int *status)
{
    char hosts[NTP_SERVER_SLOTS][NTP_SERVER_LEN];
    char timezone[NTP_TIMEZONE_LEN];
    size_t count = 0;
    if (ethernet_w5500_ntp_load(hosts, &count, timezone) != ESP_OK) {
        return respond_err(resp, status, 500, "ntp config lock failed");
    }

    JSON_Value *res = json_value_init_object();
    if (!res) return respond_err(resp, status, 500, "oom");
    JSON_Object *obj = json_value_get_object(res);
    JSON_Value *arr_v = json_value_init_array();
    JSON_Array *arr = json_value_get_array(arr_v);
    for (size_t i = 0; i < count; i++) json_array_append_string(arr, hosts[i]);
    json_object_set_value(obj, "servers", arr_v);
    json_object_set_string(obj, "timezone", timezone);
    return respond(resp, status, 200, res);
}

static esp_err_t cr_ntp_set(const char *body, char **resp, int *status)
{
    JSON_Value *in = json_parse_string(body);
    if (!in) return respond_err(resp, status, 400, "Invalid JSON");
    JSON_Object *j = json_value_get_object(in);
    JSON_Value *servers_v = j ? json_object_get_value(j, "servers") : NULL;
    if (!servers_v || json_value_get_type(servers_v) != JSONArray) {
        json_value_free(in);
        return respond_err(resp, status, 400, "servers must be an array of 1 to 3 hosts");
    }

    JSON_Value *timezone_v = json_object_get_value(j, "timezone");
    const char *timezone_in = json_value_get_string(timezone_v);
    if (timezone_v && !ethernet_w5500_ntp_timezone_valid(timezone_in)) {
        json_value_free(in);
        return respond_err(resp, status, 400, "invalid timezone");
    }
    char timezone[NTP_TIMEZONE_LEN] = {0};
    if (timezone_in) strcpy(timezone, timezone_in);

    JSON_Array *arr = json_value_get_array(servers_v);
    size_t n = json_array_get_count(arr);
    if (n < 1 || n > NTP_SERVER_SLOTS) {
        json_value_free(in);
        return respond_err(resp, status, 400, "servers must be an array of 1 to 3 hosts");
    }

    char hosts[NTP_SERVER_SLOTS][NTP_SERVER_LEN];
    for (size_t i = 0; i < n; i++) {
        const char *server = json_array_get_string(arr, i);
        if (!server || strlen(server) >= NTP_SERVER_LEN || !ethernet_w5500_ntp_host_valid(server)) {
            json_value_free(in);
            return respond_err(resp, status, 400, "invalid ntp server");
        }
        for (size_t k = 0; k < i; k++) {
            if (ethernet_w5500_ntp_same_host(hosts[k], server)) {
                json_value_free(in);
                return respond_err(resp, status, 400, "duplicate ntp server");
            }
        }
        memcpy(hosts[i], server, strlen(server) + 1);
    }
    json_value_free(in);

    JSON_Value *out = json_value_init_object();
    JSON_Value *ntp_v = json_value_init_object();
    JSON_Value *out_arr_v = json_value_init_array();
    if (!out || !ntp_v || !out_arr_v) {
        if (out) json_value_free(out);
        if (ntp_v) json_value_free(ntp_v);
        if (out_arr_v) json_value_free(out_arr_v);
        return respond_err(resp, status, 500, "oom");
    }
    JSON_Object *obj = json_value_get_object(out);
    JSON_Object *ntp = json_value_get_object(ntp_v);
    JSON_Array *out_arr = json_value_get_array(out_arr_v);
    for (size_t i = 0; i < n; i++) json_array_append_string(out_arr, hosts[i]);
    json_object_set_value(ntp, "servers", out_arr_v);
    json_object_set_value(obj, "ntp", ntp_v);

    if (ethernet_w5500_ntp_config_begin() != ESP_OK) {
        json_value_free(out);
        return respond_err(resp, status, 500, "ntp config lock failed");
    }
    /* 兼容旧客户端只更新服务器：在同一事务内读取并保留已保存时区。 */
    if (!timezone[0]) ethernet_w5500_ntp_load_locked(NULL, NULL, timezone);
    JSON_Status written = json_object_set_string(ntp, "timezone", timezone);
    if (written == JSONSuccess) written = json_serialize_to_file_checked(out, NTP_CONFIG_PATH);
    esp_err_t applied = ESP_OK;
    if (written == JSONSuccess) {
        applied = ethernet_w5500_ntp_apply_timezone(timezone);
        ethernet_w5500_sntp_config_changed();
    }
    ethernet_w5500_ntp_config_end();
    json_value_free(out);
    if (written != JSONSuccess) {
        ESP_LOGE(TAG, "set ntp: write failed");
        return respond_err(resp, status, 500, "write failed");
    }
    if (applied != ESP_OK) {
        return respond_err(resp, status, 500, "config saved but timezone apply failed");
    }

    JSON_Value *ok = json_value_init_object();
    if (!ok) return respond_err(resp, status, 500, "oom");
    json_object_set_boolean(json_value_get_object(ok), "applied", true);
    return respond(resp, status, 200, ok);
}

/* ===== ethernet ===== */

static esp_err_t cr_eth_get(char **resp, int *status)
{
    JSON_Value *root = parse_eth_config_with_backup();
    if (!root) {
        root = json_value_init_object();
        JSON_Object *o = json_value_get_object(root);
        json_object_set_value(o, "ethernet", json_value_init_object());
        JSON_Object *e = json_object_get_object(o, "ethernet");
        json_object_set_boolean(e, "power_on", true);
#if W5500_USE_STATIC_IP
        json_object_set_boolean(e, "use_dhcp", false);
        json_object_set_string(e, "static_ip", W5500_STATIC_IP);
        json_object_set_string(e, "static_netmask", W5500_STATIC_NETMASK);
        json_object_set_string(e, "static_gateway", W5500_STATIC_GATEWAY);
        json_object_set_string(e, "static_dns_main", W5500_STATIC_DNS_MAIN);
        json_object_set_string(e, "static_dns_backup", W5500_STATIC_DNS_BACKUP);
#else
        json_object_set_boolean(e, "use_dhcp", true);
        json_object_set_string(e, "static_ip", "192.168.1.50");
        json_object_set_string(e, "static_netmask", "255.255.255.0");
        json_object_set_string(e, "static_gateway", "192.168.1.1");
        json_object_set_string(e, "static_dns_main", "223.5.5.5");
        json_object_set_string(e, "static_dns_backup", "114.114.114.114");
#endif
    }

    JSON_Object *o = json_value_get_object(root);
    JSON_Object *eth = o ? json_object_get_object(o, "ethernet") : NULL;
    if (!eth) { json_value_free(root); return respond_err(resp, status, 500, "bad eth_config"); }

    JSON_Value *res = json_value_init_object();
    JSON_Object *robj = json_value_get_object(res);
    json_object_set_boolean(robj, "is_dhcp", json_object_get_boolean(eth, "use_dhcp"));
    json_object_set_string(robj, "static_ip", json_object_get_string(eth, "static_ip"));
    json_object_set_string(robj, "static_netmask", json_object_get_string(eth, "static_netmask"));
    json_object_set_string(robj, "static_gateway", json_object_get_string(eth, "static_gateway"));
    json_object_set_string(robj, "static_dns_main", json_object_get_string(eth, "static_dns_main"));
    json_object_set_string(robj, "static_dns_backup", json_object_get_string(eth, "static_dns_backup"));
    JSON_Value *power_v = json_object_get_value(eth, "power_on");
    bool power_on = true;
    if (power_v && json_value_get_type(power_v) == JSONBoolean) {
        power_on = json_object_get_boolean(eth, "power_on") != 0;
    }
    json_object_set_boolean(robj, "power_on", power_on);
    json_value_free(root);
    return respond(resp, status, 200, res);
}

static esp_err_t cr_eth_set(const char *body, char **resp, int *status)
{
    JSON_Value *in = json_parse_string(body);
    if (!in) return respond_err(resp, status, 400, "Invalid JSON");
    JSON_Object *j = json_value_get_object(in);

    JSON_Value *out = json_value_init_object();
    JSON_Object *o = json_value_get_object(out);
    json_object_set_value(o, "ethernet", json_value_init_object());
    JSON_Object *eth = json_object_get_object(o, "ethernet");

    /* 保留旧值，用 incoming 覆盖 */
    JSON_Value *cur = parse_eth_config_with_backup();
    JSON_Object *cur_e = NULL;
    if (cur) {
        JSON_Object *cur_o = json_value_get_object(cur);
        cur_e = cur_o ? json_object_get_object(cur_o, "ethernet") : NULL;
    }

    JSON_Value *incoming_power = json_object_get_value(j, "power_on");
    if (incoming_power && json_value_get_type(incoming_power) != JSONBoolean) {
        json_value_free(in);
        if (cur) json_value_free(cur);
        json_value_free(out);
        return respond_err(resp, status, 400, "power_on must be boolean");
    }

    bool power_on = true;
    if (cur_e) {
        JSON_Value *stored_power = json_object_get_value(cur_e, "power_on");
        if (stored_power && json_value_get_type(stored_power) == JSONBoolean) {
            power_on = json_object_get_boolean(cur_e, "power_on") != 0;
        }
    }
    if (incoming_power) power_on = json_object_get_boolean(j, "power_on") != 0;
    json_object_set_boolean(eth, "power_on", power_on);

    bool is_dhcp = json_has(j, "is_dhcp")
        ? json_object_get_boolean(j, "is_dhcp")
        : (cur_e ? json_object_get_boolean(cur_e, "use_dhcp") : true);

    const char *val;
    val = json_object_get_string(j, "static_ip");
    if (!val && cur_e) val = json_object_get_string(cur_e, "static_ip");
    json_object_set_string(eth, "static_ip", val ? val : "192.168.1.50");

    val = json_object_get_string(j, "static_netmask");
    if (!val && cur_e) val = json_object_get_string(cur_e, "static_netmask");
    json_object_set_string(eth, "static_netmask", val ? val : "255.255.255.0");

    val = json_object_get_string(j, "static_gateway");
    if (!val && cur_e) val = json_object_get_string(cur_e, "static_gateway");
    json_object_set_string(eth, "static_gateway", val ? val : "192.168.1.1");

    val = json_object_get_string(j, "static_dns_main");
    if (!val && cur_e) val = json_object_get_string(cur_e, "static_dns_main");
    json_object_set_string(eth, "static_dns_main", val ? val : "223.5.5.5");

    val = json_object_get_string(j, "static_dns_backup");
    if (!val && cur_e) val = json_object_get_string(cur_e, "static_dns_backup");
    json_object_set_string(eth, "static_dns_backup", val ? val : "114.114.114.114");

    json_object_set_boolean(eth, "use_dhcp", is_dhcp);

    JSON_Status wst = json_serialize_to_file_checked(out, "/spiffs/eth_config.json");
    json_value_free(in);
    if (cur) json_value_free(cur);
    json_value_free(out);

    if (wst != JSONSuccess) {
        ESP_LOGE(TAG, "set ethernet: write failed");
        JSON_Value *r = json_value_init_object();
        JSON_Object *ro = json_value_get_object(r);
        json_object_set_boolean(ro, "applied", false);
        json_object_set_string(ro, "error", "write failed");
        return respond(resp, status, 500, r);
    }

    esp_err_t power_err = ESP_OK;
    if (power_on != ethernet_w5500_power_is_on()) {
        if (!power_on) net_route_mgr_set_eth_netif(NULL);
        power_err = ethernet_w5500_power_set(power_on);
        net_route_mgr_set_eth_netif(
            power_err == ESP_OK && power_on ? ethernet_w5500_get_netif() : NULL
        );
    }
    if (power_err != ESP_OK) {
        JSON_Value *failed = json_value_init_object();
        JSON_Object *failed_o = json_value_get_object(failed);
        json_object_set_boolean(failed_o, "applied", false);
        json_object_set_boolean(failed_o, "power_on", power_on);
        json_object_set_string(failed_o, "error", esp_err_to_name(power_err));
        return respond(resp, status, 500, failed);
    }

    JSON_Value *ok = json_value_init_object();
    JSON_Object *oko = json_value_get_object(ok);
    json_object_set_boolean(oko, "applied", true);
    json_object_set_boolean(oko, "power_on", power_on);
    return respond(resp, status, 200, ok);
}

/* ===== wifi ===== */

static esp_err_t cr_wifi_get(char **resp, int *status)
{
    wifi_desired_view_t v;
    if (wifi_desired_get(&v) != ESP_OK)
        return respond_err(resp, status, 500, "config parse failed");

    JSON_Value *res = json_value_init_object();
    JSON_Object *o = json_value_get_object(res);
    json_object_set_boolean(o, "enabled", v.rf_enabled);
    json_object_set_string(o, "ssid", v.ssid);
    json_object_set_number(o, "channel", (double)v.channel);
    json_object_set_number(o, "max_connections", (double)v.max_connections);
    json_object_set_boolean(o, "password_set", v.password_set);

    JSON_Value *sta_v = json_value_init_object();
    JSON_Object *sta_o = json_value_get_object(sta_v);
    json_object_set_boolean(sta_o, "enabled", v.sta.enabled);
    json_object_set_string(sta_o, "ssid", v.sta.ssid);
    json_object_set_boolean(sta_o, "password_set", v.sta.password_set);
    json_object_set_value(o, "sta", sta_v);

    return respond(resp, status, 200, res);
}

static esp_err_t cr_wifi_set(const char *body, char **resp, int *status)
{
    JSON_Value *in = json_parse_string(body);
    if (!in) return respond_err(resp, status, 400, "Invalid JSON");
    JSON_Object *j = json_value_get_object(in);

    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));

    if (json_has(j, "enabled")) {
        JSON_Value *ev = json_object_get_value(j, "enabled");
        if (!ev || json_value_get_type(ev) != JSONBoolean) {
            json_value_free(in);
            JSON_Value *r = json_value_init_object();
            JSON_Object *ro = json_value_get_object(r);
            json_object_set_boolean(ro, "applied", false);
            json_object_set_string(ro, "error", "enabled must be boolean");
            return respond(resp, status, 400, r);
        }
        p.has_rf_enabled = true;
        p.rf_enabled = (json_object_get_boolean(j, "enabled") == 1);
    }
    if (json_has(j, "password")) {
        p.has_password = true;
        const char *s = json_object_get_string(j, "password");
        if (s) strncpy(p.password, s, sizeof(p.password) - 1);
    }
    if (json_has(j, "channel")) {
        p.has_channel = true;
        p.channel = (uint8_t)json_object_get_number(j, "channel");
    }
    if (json_has(j, "max_connections")) {
        p.has_max_connections = true;
        p.max_connections = (uint8_t)json_object_get_number(j, "max_connections");
    }

    JSON_Object *sta_in = json_object_get_object(j, "sta");
    if (sta_in) {
        p.has_sta = true;
        if (json_has(sta_in, "enabled")) {
            JSON_Value *sev = json_object_get_value(sta_in, "enabled");
            if (!sev || json_value_get_type(sev) != JSONBoolean) {
                json_value_free(in);
                JSON_Value *r = json_value_init_object();
                JSON_Object *ro = json_value_get_object(r);
                json_object_set_boolean(ro, "applied", false);
                json_object_set_string(ro, "error", "sta.enabled must be boolean");
                return respond(resp, status, 400, r);
            }
            p.sta.has_enabled = true;
            p.sta.enabled = json_object_get_boolean(sta_in, "enabled") == 1;
        }
        if (json_has(sta_in, "ssid")) {
            p.sta.has_ssid = true;
            const char *sta_ssid = json_object_get_string(sta_in, "ssid");
            if (sta_ssid) strncpy(p.sta.ssid, sta_ssid, sizeof(p.sta.ssid) - 1);
        }
        if (json_has(sta_in, "password")) {
            p.sta.has_password = true;
            const char *sta_pw = json_object_get_string(sta_in, "password");
            if (sta_pw) strncpy(p.sta.password, sta_pw, sizeof(p.sta.password) - 1);
        }
    }

    json_value_free(in);

    esp_err_t serr = wifi_desired_set(&p);
    if (serr != ESP_OK) {
        ESP_LOGE(TAG, "set wifi: wifi_desired_set -> %s", esp_err_to_name(serr));
        JSON_Value *r = json_value_init_object();
        JSON_Object *ro = json_value_get_object(r);
        json_object_set_boolean(ro, "applied", false);
        json_object_set_string(ro, "error", "save failed");
        return respond(resp, status, 500, r);
    }

    JSON_Value *ok = json_value_init_object();
    json_object_set_boolean(json_value_get_object(ok), "applied", true);
    return respond(resp, status, 200, ok);
}

/* ===== lora ===== */

static esp_err_t cr_lora_get(char **resp, int *status)
{
    JSON_Value *gc = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (!gc) { ESP_LOGE(TAG, "get lora: parse global_conf.json failed"); return respond_err(resp, status, 500, "config parse failed"); }

    JSON_Object *gco = json_value_get_object(gc);
    JSON_Object *gw  = gco ? json_object_get_object(gco, "gateway_conf") : NULL;
    JSON_Object *sx  = gco ? json_object_get_object(gco, "SX130x_conf")  : NULL;
    if (!gw || !sx) { json_value_free(gc); return respond_err(resp, status, 500, "bad config shape"); }

    JSON_Value *res = json_value_init_object();
    JSON_Object *o  = json_value_get_object(res);

    const char *gid = json_object_get_string(gw, "gateway_ID");
    if (gid) json_object_set_string(o, "gateway_id", gid);
    const char *srv = json_object_get_string(gw, "server_address");
    if (srv) json_object_set_string(o, "server_address", srv);
    const char *region = json_object_get_string(gw, "region");
    json_object_set_string(o, "region", region ? region : "CN470");

    static const char *num_keys[] = {
        "serv_port_up", "serv_port_down", "keepalive_interval", "stat_interval", "push_timeout_ms",
        "beacon_period", "beacon_freq_hz", "beacon_datarate", "beacon_bw_hz", "beacon_power", "beacon_infodesc",
        NULL
    };
    for (int i = 0; num_keys[i]; i++) {
        if (json_has(gw, num_keys[i]))
            json_object_set_number(o, num_keys[i], json_object_get_number(gw, num_keys[i]));
    }

    JSON_Value *ls_v = json_object_get_value(sx, "chan_Lora_std");
    if (ls_v) {
        JSON_Value *ls_copy = json_value_deep_copy(ls_v);
        if (ls_copy) json_object_set_value(o, "chan_Lora_std", ls_copy);
    }

    JSON_Object *r0 = json_object_get_object(sx, "radio_0");
    JSON_Object *r1 = json_object_get_object(sx, "radio_1");
    double r0_freq = r0 ? json_object_get_number(r0, "freq") : 0;
    double r1_freq = r1 ? json_object_get_number(r1, "freq") : 0;

    JSON_Value *freqs_v  = json_value_init_array();
    JSON_Array *freqs    = json_value_get_array(freqs_v);
    JSON_Value *radios_v = json_value_init_array();
    JSON_Array *radios   = json_value_get_array(radios_v);
    for (int i = 0; i < 8; i++) {
        char key[24];
        snprintf(key, sizeof(key), "chan_multiSF_%d", i);
        JSON_Object *ch = json_object_get_object(sx, key);
        JSON_Value *radio_v = ch ? json_object_get_value(ch, "radio") : NULL;
        if (!radio_v || json_value_get_type(radio_v) != JSONNumber) {
            goto lora_invalid_radio;
        }
        double radio_number = json_value_get_number(radio_v);
        if (radio_number != 0 && radio_number != 1) {
            goto lora_invalid_radio;
        }
        int radio = (int)radio_number;
        double iff = json_object_get_number(ch, "if");
        double f = (radio == 1 ? r1_freq : r0_freq) + iff;
        json_array_append_number(freqs, f);
        json_array_append_number(radios, radio);
    }
    json_object_set_value(o, "chan_freqs", freqs_v);
    json_object_set_value(o, "chan_radios", radios_v);

    const char *drv = json_object_get_string(gco, "uplink_driver");
    json_object_set_string(o, "uplink_driver", drv ? drv : "pktfwd");

    json_value_free(gc);
    return respond(resp, status, 200, res);

lora_invalid_radio:
    json_value_free(radios_v);
    json_value_free(freqs_v);
    json_value_free(res);
    json_value_free(gc);
    return respond_err(resp, status, 500, "invalid chan_multiSF radio");
}

static esp_err_t cr_lora_set(const char *body, char **resp, int *status)
{
    JSON_Value *in = json_parse_string(body);
    if (!in) return respond_err(resp, status, 400, "Invalid JSON");
    JSON_Object *j = json_value_get_object(in);

    JSON_Value *gc = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (!gc) { json_value_free(in); return respond_err(resp, status, 500, "config parse failed"); }
    JSON_Object *gco = json_value_get_object(gc);
    JSON_Object *gw  = gco ? json_object_get_object(gco, "gateway_conf") : NULL;
    JSON_Object *sx  = gco ? json_object_get_object(gco, "SX130x_conf")  : NULL;
    if (!gw || !sx) { json_value_free(gc); json_value_free(in); return respond_err(resp, status, 500, "bad config shape"); }

    /* uplink_driver：捕获旧值（落盘前），校验并写入 gco 顶层。 */
    char old_drv[16] = "pktfwd";
    {
        const char *od = json_object_get_string(gco, "uplink_driver");
        if (od) { strncpy(old_drv, od, sizeof(old_drv) - 1); old_drv[sizeof(old_drv) - 1] = 0; }
    }
    uplink_driver_t expected_driver = uplink_driver_parse(old_drv);
    bool driver_changed = false;
    if (json_has(j, "uplink_driver")) {
        const char *nd = json_object_get_string(j, "uplink_driver");
        if (!nd || (strcmp(nd, "pktfwd") != 0 && strcmp(nd, "station") != 0)) {
            json_value_free(gc); json_value_free(in);
            return respond_err(resp, status, 400, "uplink_driver must be 'pktfwd' or 'station'");
        }
        json_object_set_string(gco, "uplink_driver", nd);
        expected_driver = uplink_driver_parse(nd);
        driver_changed = (strcmp(nd, old_drv) != 0);
    }

    if (json_has(j, "server_address"))
        json_object_set_string(gw, "server_address", json_object_get_string(j, "server_address"));

    static const char *num_keys[] = {
        "serv_port_up", "serv_port_down", "keepalive_interval", "stat_interval", "push_timeout_ms",
        "beacon_period", "beacon_freq_hz", "beacon_datarate", "beacon_bw_hz", "beacon_power", "beacon_infodesc",
        NULL
    };
    for (int i = 0; num_keys[i]; i++) {
        if (json_has(j, num_keys[i]))
            json_object_set_number(gw, num_keys[i], json_object_get_number(j, num_keys[i]));
    }

    JSON_Object *ls_in = json_object_get_object(j, "chan_Lora_std");
    if (ls_in) {
        JSON_Object *ls = json_object_get_object(sx, "chan_Lora_std");
        if (!ls) {
            json_object_set_value(sx, "chan_Lora_std", json_value_init_object());
            ls = json_object_get_object(sx, "chan_Lora_std");
        }
        if (json_has(ls_in, "enable"))        json_object_set_boolean(ls, "enable", json_object_get_boolean(ls_in, "enable"));
        if (json_has(ls_in, "radio"))         json_object_set_number(ls, "radio", json_object_get_number(ls_in, "radio"));
        if (json_has(ls_in, "if"))            json_object_set_number(ls, "if", json_object_get_number(ls_in, "if"));
        if (json_has(ls_in, "bandwidth"))     json_object_set_number(ls, "bandwidth", json_object_get_number(ls_in, "bandwidth"));
        if (json_has(ls_in, "spread_factor")) json_object_set_number(ls, "spread_factor", json_object_get_number(ls_in, "spread_factor"));
    }

    JSON_Array *cf = json_object_get_array(j, "chan_freqs");
    if (cf) {
        if (json_array_get_count(cf) != 8) {
            json_value_free(gc); json_value_free(in);
            return respond_err(resp, status, 400, "chan_freqs must have 8 elements");
        }
        double targets[8];
        int    radios[8];
        for (int i = 0; i < 8; i++) {
            char key[24];
            snprintf(key, sizeof(key), "chan_multiSF_%d", i);
            JSON_Object *ch = json_object_get_object(sx, key);
            if (!ch) { json_value_free(gc); json_value_free(in); return respond_err(resp, status, 500, "missing chan_multiSF"); }
            radios[i]  = (int)json_object_get_number(ch, "radio");
            targets[i] = json_array_get_number(cf, i);
        }
        double rfreq[2] = {0, 0};
        bool   present[2] = {false, false};
        double rmin[2], rmax[2];
        for (int i = 0; i < 8; i++) {
            int k = (radios[i] == 1) ? 1 : 0;
            if (!present[k]) { rmin[k] = rmax[k] = targets[i]; present[k] = true; }
            else {
                if (targets[i] < rmin[k]) rmin[k] = targets[i];
                if (targets[i] > rmax[k]) rmax[k] = targets[i];
            }
        }
        for (int k = 0; k < 2; k++) {
            if (!present[k]) {
                JSON_Object *r = json_object_get_object(sx, k == 0 ? "radio_0" : "radio_1");
                if (r) rfreq[k] = json_object_get_number(r, "freq");
                continue;
            }
            if ((rmax[k] - rmin[k]) > 800000.0) {
                json_value_free(gc); json_value_free(in);
                return respond_err(resp, status, 400, "Channel span on a radio exceeds 800 kHz (radio IF window)");
            }
            double mid = (rmin[k] + rmax[k]) / 2.0;
            double lo = rmax[k] - 400000.0;
            double hi = rmin[k] + 400000.0;
            double snapped   = floor(mid / 100000.0 + 0.5) * 100000.0;
            double low_grid  = ceil (lo  / 100000.0) * 100000.0;
            double high_grid = floor(hi  / 100000.0) * 100000.0;
            if (low_grid > high_grid) {
                json_value_free(gc); json_value_free(in);
                return respond_err(resp, status, 400, "Channel layout has no valid 100 kHz-aligned radio center");
            }
            if (snapped < low_grid)  snapped = low_grid;
            if (snapped > high_grid) snapped = high_grid;
            rfreq[k] = snapped;
        }
        double ifs[8];
        for (int i = 0; i < 8; i++) {
            int k = (radios[i] == 1) ? 1 : 0;
            ifs[i] = targets[i] - rfreq[k];
            if (ifs[i] > 400000.0 || ifs[i] < -400000.0) {
                json_value_free(gc); json_value_free(in);
                return respond_err(resp, status, 400, "Channel IF offset exceeds +/-400 kHz hardware limit");
            }
        }
        for (int k = 0; k < 2; k++) {
            JSON_Object *r = json_object_get_object(sx, k == 0 ? "radio_0" : "radio_1");
            if (r) json_object_set_number(r, "freq", rfreq[k]);
        }
        for (int i = 0; i < 8; i++) {
            char key[24];
            snprintf(key, sizeof(key), "chan_multiSF_%d", i);
            JSON_Object *ch = json_object_get_object(sx, key);
            if (ch) json_object_set_number(ch, "if", ifs[i]);
        }
    }

    bool auto_restart = true;
    if (json_has(j, "restart")) auto_restart = json_object_get_boolean(j, "restart");

    if (driver_changed)
        begin_uplink_driver_change();
    JSON_Status st = json_serialize_to_file(gc, "/spiffs/global_conf.json");
    if (driver_changed)
        finish_uplink_driver_change(st == JSONSuccess);
    json_value_free(gc);
    json_value_free(in);
    if (st != JSONSuccess) {
        ESP_LOGE(TAG, "set lora: write global_conf.json failed");
        return respond_err(resp, status, 500, "write failed");
    }

    JSON_Value *r = json_value_init_object();
    JSON_Object *ro = json_value_get_object(r);
    json_object_set_boolean(ro, "applied", true);

    if (driver_changed) {
        /* 切换上行驱动：一律冷重启（重载全部配置），绝不叠加 pkt_fwd 热重启
         * （旧驱动若是 station，热重启会误启 pkt_fwd 撞 SX1302）。短路返回。 */
        json_object_set_boolean(ro, "reboot_required", true);
        config_rpc_schedule_reboot();
        return respond(resp, status, 200, r);
    }

    /* 按持久化后的期望驱动调度；即使上次启动失败，也要允许通知 worker 重试。 */
    if (auto_restart && expected_driver == UPLINK_PKTFWD) {
        if (config_rpc_schedule_pkt_fwd_restart() != ESP_OK) {
            json_value_free(r);
            return respond_err(resp, status, 500,
                               "配置已保存，但重启调度失败");
        }
        json_object_set_boolean(ro, "restart_scheduled", true);
    } else {
        json_object_set_boolean(ro, "restart_scheduled", false);
        if (expected_driver != UPLINK_PKTFWD)
            json_object_set_string(ro, "note", "BasicStation 模式不启动 packet forwarder");
        else
            json_object_set_string(ro, "note", "配置已保存，未请求 LoRa 重启");
    }
    return respond(resp, status, 200, r);
}

/* ===== cellular ===== */

static esp_err_t cr_cellular_get(char **resp, int *status)
{
    cell_config_t cfg;
    cellular_config_load(&cfg);

    JSON_Value  *res  = json_value_init_object();
    JSON_Object *robj = json_value_get_object(res);
    json_object_set_boolean(robj, "enabled",      cfg.enabled);
    json_object_set_string (robj, "apn",          cfg.apn);
    json_object_set_string (robj, "username",     cfg.username);
    json_object_set_boolean(robj, "password_set", cfg.password[0] != '\0');
    json_object_set_boolean(robj, "pin_set",      cfg.pin[0]      != '\0');
    json_object_set_string (robj, "priority",     cfg.priority == CELL_PRIORITY_PRIMARY ? "primary" : "backup");
    return respond(resp, status, 200, res);
}

static esp_err_t cr_cellular_set(const char *body, char **resp, int *status)
{
    JSON_Value *in = json_parse_string(body);
    if (!in) return respond_err(resp, status, 400, "Invalid JSON");
    JSON_Object *j = json_value_get_object(in);

    cell_config_t cur;
    cellular_config_load(&cur);
    cell_config_t next = cur;

    if (json_has(j, "enabled")) next.enabled = json_object_get_boolean(j, "enabled");
    const char *s_;
    if ((s_ = json_object_get_string(j, "apn")))      { next.apn[0]      = '\0'; strncpy(next.apn,      s_, sizeof(next.apn)      - 1); }
    if ((s_ = json_object_get_string(j, "username"))) { next.username[0] = '\0'; strncpy(next.username, s_, sizeof(next.username) - 1); }
    if ((s_ = json_object_get_string(j, "password")) && s_[0] != '\0') {
        next.password[0] = '\0'; strncpy(next.password, s_, sizeof(next.password) - 1);
    }
    if ((s_ = json_object_get_string(j, "pin")) && s_[0] != '\0') {
        next.pin[0] = '\0'; strncpy(next.pin, s_, sizeof(next.pin) - 1);
    }
    if ((s_ = json_object_get_string(j, "priority"))) {
        next.priority = (strcmp(s_, "primary") == 0 || strcmp(s_, "4g") == 0) ? CELL_PRIORITY_PRIMARY : CELL_PRIORITY_BACKUP;
    }

    json_value_free(in);
    if (cellular_config_save(&next) != ESP_OK)
        return respond_err(resp, status, 500, "save failed");

    /* 运行时副作用 */
    net_route_mgr_set_priority(next.priority == CELL_PRIORITY_PRIMARY ? NET_LINK_4G : NET_LINK_ETH);

    bool connection_changed =
        strcmp(cur.apn, next.apn) != 0 ||
        strcmp(cur.username, next.username) != 0 ||
        strcmp(cur.password, next.password) != 0 ||
        strcmp(cur.pin, next.pin) != 0;

    esp_err_t apply_err = ESP_OK;
    if (!next.enabled) {
        apply_err = cellular_4g_deinit();
    } else if (connection_changed) {
        apply_err = cellular_4g_deinit();
        if (apply_err == ESP_OK)
            apply_err = cellular_4g_init();
    } else {
        /* 即使持久化配置未变化也调用幂等 init，使上次启动失败可以重试。 */
        apply_err = cellular_4g_init();
    }

    if (apply_err != ESP_OK) {
        ESP_LOGE(TAG, "4G 配置已保存，但运行时应用失败：%s",
                 esp_err_to_name(apply_err));
        return respond_err(resp, status, 500,
                           "配置已保存，但运行时应用失败");
    }

    JSON_Value *ok = json_value_init_object();
    json_object_set_boolean(json_value_get_object(ok), "applied", true);
    return respond(resp, status, 200, ok);
}

/* ===== mqtt_bridge ===== */

static esp_err_t cr_mqtt_bridge_get(char **resp, int *status)
{
    mqtt_bridge_config_t cfg;
    mqtt_bridge_config_load(&cfg);

    struct stat stbuf;
    bool ca_present   = (stat(MQTT_BRIDGE_CA_PATH,         &stbuf) == 0);
    bool cert_present = (stat(MQTT_BRIDGE_CLIENT_CRT_PATH, &stbuf) == 0);
    bool key_present  = (stat(MQTT_BRIDGE_CLIENT_KEY_PATH, &stbuf) == 0);

    JSON_Value  *res  = json_value_init_object();
    JSON_Object *o    = json_value_get_object(res);
    json_object_set_boolean(o, "enabled",       cfg.enabled);
    json_object_set_string (o, "broker_uri",    cfg.broker_uri);
    json_object_set_string (o, "client_id",     cfg.client_id);
    json_object_set_string (o, "username",      cfg.username);
    json_object_set_boolean(o, "password_set",  cfg.password[0] != '\0');
    json_object_set_number (o, "qos_up",        cfg.qos_up);
    json_object_set_number (o, "qos_dn",        cfg.qos_dn);
    json_object_set_number (o, "keepalive",     cfg.keepalive);
    json_object_set_boolean(o, "clean_session", cfg.clean_session);

    json_object_set_value(o, "tls", json_value_init_object());
    JSON_Object *tls = json_object_get_object(o, "tls");
    json_object_set_boolean(tls, "use_bundle",   cfg.tls.use_bundle);
    json_object_set_boolean(tls, "client_auth",  cfg.tls.client_auth);
    json_object_set_boolean(tls, "ca_present",   ca_present);
    json_object_set_boolean(tls, "cert_present", cert_present);
    json_object_set_boolean(tls, "key_present",  key_present);

    json_object_set_number(o, "local_port_up", cfg.local_port_up);
    json_object_set_number(o, "local_port_dn", cfg.local_port_dn);
    return respond(resp, status, 200, res);
}

static esp_err_t cr_mqtt_bridge_set(const char *body, char **resp, int *status)
{
    JSON_Value *in = json_parse_string(body);
    if (!in) return respond_err(resp, status, 400, "Invalid JSON");
    JSON_Object *j = json_value_get_object(in);

    mqtt_bridge_config_t cur;
    mqtt_bridge_config_load(&cur);
    mqtt_bridge_config_t next = cur;

    const char *s_;
    if (json_has(j, "enabled"))       next.enabled       = json_object_get_boolean(j, "enabled");
    if (json_has(j, "clean_session")) next.clean_session = json_object_get_boolean(j, "clean_session");

    if ((s_ = json_object_get_string(j, "broker_uri"))) { next.broker_uri[0] = '\0'; strncpy(next.broker_uri, s_, sizeof(next.broker_uri) - 1); }
    if ((s_ = json_object_get_string(j, "client_id")))  { next.client_id[0]  = '\0'; strncpy(next.client_id,  s_, sizeof(next.client_id)  - 1); }
    if ((s_ = json_object_get_string(j, "username")))   { next.username[0]   = '\0'; strncpy(next.username,   s_, sizeof(next.username)   - 1); }
    if ((s_ = json_object_get_string(j, "password")) && s_[0] != '\0') {
        next.password[0] = '\0'; strncpy(next.password, s_, sizeof(next.password) - 1);
    }

    JSON_Value *v_qu = json_object_get_value(j, "qos_up");
    if (v_qu && json_value_get_type(v_qu) == JSONNumber) { int q = (int)json_object_get_number(j, "qos_up"); if (q == 0 || q == 1) next.qos_up = q; }
    JSON_Value *v_qd = json_object_get_value(j, "qos_dn");
    if (v_qd && json_value_get_type(v_qd) == JSONNumber) { int q = (int)json_object_get_number(j, "qos_dn"); if (q == 0 || q == 1) next.qos_dn = q; }
    JSON_Value *v_ka = json_object_get_value(j, "keepalive");
    if (v_ka && json_value_get_type(v_ka) == JSONNumber) { int k = (int)json_object_get_number(j, "keepalive"); if (k >= 5 && k <= 3600) next.keepalive = k; }

    JSON_Object *tls = json_object_get_object(j, "tls");
    if (tls) {
        if (json_has(tls, "use_bundle"))  next.tls.use_bundle  = json_object_get_boolean(tls, "use_bundle");
        if (json_has(tls, "client_auth")) next.tls.client_auth = json_object_get_boolean(tls, "client_auth");
    }

    JSON_Value *v_pu = json_object_get_value(j, "local_port_up");
    if (v_pu && json_value_get_type(v_pu) == JSONNumber) { int p = (int)json_object_get_number(j, "local_port_up"); if (p > 0 && p < 65536) next.local_port_up = p; }
    JSON_Value *v_pd = json_object_get_value(j, "local_port_dn");
    if (v_pd && json_value_get_type(v_pd) == JSONNumber) { int p = (int)json_object_get_number(j, "local_port_dn"); if (p > 0 && p < 65536) next.local_port_dn = p; }

    json_value_free(in);

    if (mqtt_bridge_config_save(&next) != ESP_OK) {
        ESP_LOGE(TAG, "set mqtt_bridge: save failed");
        return respond_err(resp, status, 500, "save failed");
    }

    mqtt_bridge_apply_config();

    bool need_pkt_fwd_restart =
        (cur.enabled != next.enabled) ||
        (cur.local_port_up != next.local_port_up) ||
        (cur.local_port_dn != next.local_port_dn);
    uplink_driver_t expected_driver = uplink_driver_get();

    JSON_Value *r = json_value_init_object();
    JSON_Object *ro = json_value_get_object(r);
    json_object_set_boolean(ro, "applied", true);
    if (need_pkt_fwd_restart && expected_driver == UPLINK_PKTFWD) {
        if (config_rpc_schedule_pkt_fwd_restart() != ESP_OK) {
            json_value_free(r);
            return respond_err(resp, status, 500,
                               "配置已保存，但重启调度失败");
        }
        json_object_set_boolean(ro, "pkt_fwd_restart", true);
    } else {
        json_object_set_boolean(ro, "pkt_fwd_restart", false);
    }
    return respond(resp, status, 200, r);
}

/* ===== station（BasicStation LNS/CUPS 凭据）===== */

/* 文件存在且非空。 */
static bool station_file_present(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0;
}

/* 读 uri 文件内容到 out（去尾空白）；不存在 → out[0]=0。 */
static void station_read_uri(const char *path, char *out, size_t outsz) {
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    size_t n = fread(out, 1, outsz - 1, f);
    fclose(f);
    out[n] = 0;
    while (n && (out[n-1] == '\n' || out[n-1] == '\r' || out[n-1] == ' ' || out[n-1] == '\t'))
        out[--n] = 0;
}

/* auth 派生（同 sys_cred 规则）。 */
static const char *station_auth(bool trust, bool crt, bool key) {
    if (!trust) return "none";
    if (!crt && key) return "token";
    if (!crt || !key) return "server";
    return "cert";
}

/* 把一套（cat=tc/cups）状态写入响应对象 o。 */
static void station_get_cat(JSON_Object *o, const char *cat) {
    char uri_path[40], trust_path[40], crt_path[40], key_path[40], uri[256];
    snprintf(uri_path,   sizeof(uri_path),   "/spiffs/%s.uri",   cat);
    snprintf(trust_path, sizeof(trust_path), "/spiffs/%s.trust", cat);
    snprintf(crt_path,   sizeof(crt_path),   "/spiffs/%s.crt",   cat);
    snprintf(key_path,   sizeof(key_path),   "/spiffs/%s.key",   cat);
    station_read_uri(uri_path, uri, sizeof(uri));
    bool t = station_file_present(trust_path);
    bool c = station_file_present(crt_path);
    bool k = station_file_present(key_path);
    JSON_Value *cv = json_value_init_object();
    JSON_Object *co = json_value_get_object(cv);
    json_object_set_string (co, "uri", uri);
    json_object_set_boolean(co, "trust_set", t);
    json_object_set_boolean(co, "crt_set",   c);
    json_object_set_boolean(co, "key_set",   k);
    json_object_set_string (co, "auth", station_auth(t, c, k));
    json_object_set_value  (o, cat, cv);
}

static esp_err_t cr_station_get(char **resp, int *status) {
    JSON_Value  *res = json_value_init_object();
    JSON_Object *o   = json_value_get_object(res);
    char cups_uri[256];
    station_read_uri("/spiffs/cups.uri", cups_uri, sizeof(cups_uri));
    json_object_set_string(o, "effective_mode", cups_uri[0] ? "cups" : "direct");
    station_get_cat(o, "tc");
    station_get_cat(o, "cups");
    return respond(resp, status, 200, res);
}

/* 校验一套（cat 的 JSON 子对象 co，uri_scheme = "wss://"/"https://"）。
 * 返回 NULL 通过，否则错误串（→400）。co 为 NULL（该套未提供）视为通过。 */
static const char *station_validate_cat(JSON_Object *co, const char *uri_scheme) {
    if (!co) return NULL;
    const char *uri   = json_object_get_string(co, "uri");
    const char *trust = json_object_get_string(co, "trust");
    const char *crt   = json_object_get_string(co, "crt");
    const char *key   = json_object_get_string(co, "key");
    if (uri && uri[0] && strncmp(uri, uri_scheme, strlen(uri_scheme)) != 0)
        return "uri scheme mismatch (need wss:// for tc, https:// for cups)";
    const char *fields[4] = { uri, trust, crt, key };
    for (int i = 0; i < 4; i++)
        if (fields[i] && strlen(fields[i]) > 8192) return "credential field too large (>8KB)";
    if (trust && trust[0] && !strstr(trust, "-----BEGIN")) return "trust must be PEM";
    if (crt   && crt[0]   && !strstr(crt,   "-----BEGIN")) return "crt must be PEM";
    return NULL;
}

/* 写一个凭据元素：content NULL（字段缺）→ 不变；空串 → 删；非空 → 写。返回 0/-1。 */
static int station_write_elem(const char *cat, const char *ext, const char *content) {
    if (content == NULL) return 0;
    char path[40];
    snprintf(path, sizeof(path), "/spiffs/%s.%s", cat, ext);
    if (content[0] == '\0') { remove(path); return 0; }
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t len = strlen(content);
    int ok = (fwrite(content, 1, len, f) == len);
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

/* 写一套（co 非 NULL）。返回 0/-1。
 * 注：写循环非原子——若中途某元素写失败（罕见 SPIFFS I/O 错误），先前已写的元素
 * 已落盘但返回 -1（调用方回 500）。校验已先于写全部完成故不会因非法输入半写；
 * 真实写错误下用户重试即可。完整原子提交（tmp+rename）超出本阶段范围。 */
static int station_write_cat(JSON_Object *co, const char *cat) {
    if (!co) return 0;
    const char *exts[4] = { "uri", "trust", "crt", "key" };
    for (int i = 0; i < 4; i++) {
        const char *v = json_object_get_string(co, exts[i]);
        if (station_write_elem(cat, exts[i], v) != 0) return -1;
    }
    return 0;
}

static esp_err_t cr_station_set(const char *body, char **resp, int *status) {
    JSON_Value *in = json_parse_string(body);
    if (!in) return respond_err(resp, status, 400, "Invalid JSON");
    JSON_Object *j = json_value_get_object(in);
    JSON_Object *tc   = j ? json_object_get_object(j, "tc")   : NULL;
    JSON_Object *cups = j ? json_object_get_object(j, "cups") : NULL;

    /* 1) 校验全部（任一失败即 400，未落盘） */
    const char *err = station_validate_cat(tc, "wss://");
    if (!err) err = station_validate_cat(cups, "https://");
    if (err) { json_value_free(in); return respond_err(resp, status, 400, err); }

    /* 2) 写盘（失败 500） */
    if (station_write_cat(tc, "tc") != 0 || station_write_cat(cups, "cups") != 0) {
        json_value_free(in);
        return respond_err(resp, status, 500, "write credential failed");
    }
    json_value_free(in);

    /* 3) 响应：effective_mode（cups.uri 现状）+ 提示 */
    char cups_uri[256];
    station_read_uri("/spiffs/cups.uri", cups_uri, sizeof(cups_uri));
    bool station_active = (uplink_driver_get() == UPLINK_STATION);
    JSON_Value  *r  = json_value_init_object();
    JSON_Object *ro = json_value_get_object(r);
    json_object_set_boolean(ro, "applied", true);
    json_object_set_string (ro, "effective_mode", cups_uri[0] ? "cups" : "direct");
    json_object_set_string (ro, "note", station_active
                            ? "restart station to apply"
                            : "saved; applies when station becomes the active driver");
    return respond(resp, status, 200, r);
}

/* 状态 builder 专用：挂载失败时父对象尚未接管 child，必须由此处释放。 */
static bool status_json_add_object(JSON_Object *parent, const char *name,
                                   JSON_Object **child_out)
{
    JSON_Value *child = json_value_init_object();
    if (!child) return false;
    if (json_object_set_value(parent, name, child) != JSONSuccess) {
        json_value_free(child);
        return false;
    }
    *child_out = json_value_get_object(child);
    return *child_out != NULL;
}

static bool status_json_set_boolean(JSON_Object *object, const char *name, int value)
{
    return json_object_set_boolean(object, name, value) == JSONSuccess;
}

static bool status_json_set_string(JSON_Object *object, const char *name,
                                   const char *value)
{
    return json_object_set_string(object, name, value) == JSONSuccess;
}

static bool status_json_set_number(JSON_Object *object, const char *name, double value)
{
    return json_object_set_number(object, name, value) == JSONSuccess;
}

static esp_err_t cr_status_get(char **resp, int *status)
{
    JSON_Value *root = json_value_init_object();
    if (!root) return respond_err(resp, status, 500, "out of memory");
    JSON_Object *o = json_value_get_object(root);

    /* system */
    JSON_Object *sys = NULL;
    if (!status_json_add_object(o, "system", &sys)) goto json_failure;
    if (!status_json_set_number(sys, "uptime_seconds",
                                (double)(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000)))
        goto json_failure;
    if (!status_json_set_number(sys, "free_heap", (double)esp_get_free_heap_size()))
        goto json_failure;
    if (!status_json_set_number(sys, "total_heap",
                                (double)heap_caps_get_total_size(MALLOC_CAP_DEFAULT)))
        goto json_failure;
    if (!status_json_set_number(
        sys, "internal_free_heap",
        (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)))
        goto json_failure;
    if (!status_json_set_number(
        sys, "internal_min_free_heap",
        (double)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)))
        goto json_failure;
    if (!status_json_set_number(
        sys, "internal_largest_free_block",
        (double)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)))
        goto json_failure;
    if (!status_json_set_string(sys, "chip_model", "ESP32-S3")) goto json_failure;
    if (!status_json_set_string(sys, "sdk_version", esp_get_idf_version()))
        goto json_failure;
    {
        ota_info_t fwinfo;
        if (ota_get_info(&fwinfo) == ESP_OK) {
            if (!status_json_set_string(sys, "firmware", fwinfo.version))
                goto json_failure;
            if (!status_json_set_string(sys, "build_date", fwinfo.build_date))
                goto json_failure;
        }
    }

    /* ethernet */
    JSON_Object *eth = NULL;
    if (!status_json_add_object(o, "ethernet", &eth)) goto json_failure;
    bool eth_connected = ethernet_w5500_is_connected();
    if (!status_json_set_boolean(eth, "connected", eth_connected)) goto json_failure;
    if (!status_json_set_boolean(eth, "link_up", eth_connected)) goto json_failure;
    if (!status_json_set_boolean(eth, "power_on", ethernet_w5500_power_is_on()))
        goto json_failure;

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_ETH);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    if (!status_json_set_string(eth, "mac", mac_str)) goto json_failure;

    if (eth_connected) {
        esp_netif_ip_info_t ip_info;
        esp_netif_dns_info_t dns_main, dns_backup;
        bool is_dhcp;
        if (ethernet_w5500_get_ip_config(&ip_info, &dns_main, &dns_backup, &is_dhcp) == ESP_OK) {
            char buf[32];
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip_info.ip));
            if (!status_json_set_string(eth, "ip", buf)) goto json_failure;
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip_info.netmask));
            if (!status_json_set_string(eth, "netmask", buf)) goto json_failure;
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip_info.gw));
            if (!status_json_set_string(eth, "gateway", buf)) goto json_failure;
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&dns_main.ip.u_addr.ip4));
            if (!status_json_set_string(eth, "dns_main", buf)) goto json_failure;
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&dns_backup.ip.u_addr.ip4));
            if (!status_json_set_string(eth, "dns_backup", buf)) goto json_failure;
            if (!status_json_set_boolean(eth, "is_dhcp", is_dhcp)) goto json_failure;
        }
        int speed_mbps = 0; bool full_duplex = false;
        if (ethernet_w5500_get_link_info(&speed_mbps, &full_duplex) == ESP_OK) {
            char sbuf[8];
            snprintf(sbuf, sizeof(sbuf), "%dM", speed_mbps);
            if (!status_json_set_string(eth, "speed", sbuf)) goto json_failure;
            if (!status_json_set_string(eth, "duplex", full_duplex ? "FULL" : "HALF"))
                goto json_failure;
        } else {
            if (!status_json_set_string(eth, "speed", "-")) goto json_failure;
            if (!status_json_set_string(eth, "duplex", "-")) goto json_failure;
        }
    }

    /* wifi ap */
    JSON_Object *wifi_o = NULL;
    if (!status_json_add_object(o, "wifi_ap", &wifi_o)) goto json_failure;
    bool ap_started = wifi_ap_is_started();
    if (!status_json_set_boolean(wifi_o, "started", ap_started)) goto json_failure;
    if (!status_json_set_string(wifi_o, "ip", "192.168.4.1")) goto json_failure;
    if (ap_started) {
        wifi_desired_view_t wv;
        memset(&wv, 0, sizeof(wv));
        (void)wifi_desired_get(&wv);
        if (!status_json_set_string(wifi_o, "ssid", wv.ssid[0] ? wv.ssid : "-"))
            goto json_failure;
        if (!status_json_set_number(wifi_o, "channel", wv.channel)) goto json_failure;

        wifi_sta_list_t sta_list = {0};
        esp_netif_t *ap_netif = wifi_ap_get_netif();
        if (ap_netif && esp_wifi_ap_get_sta_list(&sta_list) == ESP_OK) {
            if (!status_json_set_number(wifi_o, "connected_stations", (double)sta_list.num))
                goto json_failure;
        } else {
            if (!status_json_set_number(wifi_o, "connected_stations", 0))
                goto json_failure;
        }
    } else {
        if (!status_json_set_string(wifi_o, "ssid", "-")) goto json_failure;
        if (!status_json_set_number(wifi_o, "channel", 0)) goto json_failure;
        if (!status_json_set_number(wifi_o, "connected_stations", 0))
            goto json_failure;
    }

    /* wifi sta (uplink) */
    char st_ssid[33] = {0}, st_ip[16] = {0};
    int st_rssi = 0;
    bool st_conn = wifi_sta_get_info(st_ssid, sizeof(st_ssid), st_ip, sizeof(st_ip), &st_rssi);
    if (!status_json_set_boolean(wifi_o, "sta_connected", st_conn)) goto json_failure;
    if (!status_json_set_string(wifi_o, "sta_ssid", st_ssid)) goto json_failure;
    if (!status_json_set_string(wifi_o, "sta_ip", st_ip)) goto json_failure;
    if (!status_json_set_number(wifi_o, "sta_rssi", st_rssi)) goto json_failure;

    /* lora */
    JSON_Object *lora = NULL;
    if (!status_json_add_object(o, "lora", &lora)) goto json_failure;
    uplink_driver_t drv = uplink_driver_get();
    bool is_station = (drv == UPLINK_STATION);
    if (!status_json_set_string(lora, "driver", uplink_driver_str(drv)))
        goto json_failure;
    if (!status_json_set_boolean(
            lora, "running", is_station ? basicstation_is_running() : pkt_fwd_is_running()))
        goto json_failure;
    if (!status_json_set_boolean(
            lora, "connected", is_station ? basicstation_tc_connected() : pkt_fwd_is_running()))
        goto json_failure;
    JSON_Value *gc = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (gc) {
        JSON_Object *gco = json_value_get_object(gc);
        JSON_Object *gw = gco ? json_object_get_object(gco, "gateway_conf") : NULL;
        if (gw) {
            const char *server_address = json_object_get_string(gw, "server_address");
            if (server_address &&
                !status_json_set_string(lora, "server_address", server_address)) {
                json_value_free(gc);
                goto json_failure;
            }
            if (!status_json_set_number(
                    lora, "serv_port_up", json_object_get_number(gw, "serv_port_up"))) {
                json_value_free(gc);
                goto json_failure;
            }
            if (!status_json_set_number(
                    lora, "serv_port_down", json_object_get_number(gw, "serv_port_down"))) {
                json_value_free(gc);
                goto json_failure;
            }
            const char *gateway_id = json_object_get_string(gw, "gateway_ID");
            if (gateway_id && !status_json_set_string(lora, "gateway_id", gateway_id)) {
                json_value_free(gc);
                goto json_failure;
            }
            const char *region = json_object_get_string(gw, "region");
            if (!status_json_set_string(lora, "region", region ? region : "CN470")) {
                json_value_free(gc);
                goto json_failure;
            }
            const char *model = json_object_get_string(gw, "model");
            if (!status_json_set_string(sys, "model", model ? model : "GD6")) {
                json_value_free(gc);
                goto json_failure;
            }
        }
        json_value_free(gc);
    }

    if (is_station) {
        char uri[160] = {0};
        FILE *f = fopen("/spiffs/tc.uri", "r");
        if (f) {
            if (fgets(uri, sizeof(uri), f)) {
                uri[strcspn(uri, "\r\n")] = '\0';
                size_t n = strlen(uri);
                while (n > 0 && (uri[n - 1] == ' ' || uri[n - 1] == '\t')) uri[--n] = '\0';
            }
            fclose(f);
        }
        if (!status_json_set_string(lora, "server_address", uri)) goto json_failure;
    }

    /* spiffs */
    JSON_Object *sp = NULL;
    if (!status_json_add_object(o, "spiffs", &sp)) goto json_failure;
    size_t total = 0, used = 0;
    esp_spiffs_info("storage", &total, &used);
    if (!status_json_set_number(sp, "total_bytes", (double)total)) goto json_failure;
    if (!status_json_set_number(sp, "used_bytes", (double)used)) goto json_failure;

    return respond(resp, status, 200, root);

json_failure:
    json_value_free(root);
    return respond_err(resp, status, 500, "out of memory");
}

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

static esp_err_t cr_cellular_status_get(char **resp, int *status)
{
    cell_status_t st;
    cellular_4g_get_status(&st);
    JSON_Value *res = json_value_init_object();
    if (!res) return respond_err(resp, status, 500, "out of memory");
    JSON_Object *robj = json_value_get_object(res);

    if (!status_json_set_boolean(robj, "modem_present", st.modem_present))
        goto json_failure;
    if (!status_json_set_string(robj, "sim_state", sim_state_str(st.sim_state)))
        goto json_failure;
    if (!status_json_set_string(robj, "reg_state", reg_state_str(st.reg_state)))
        goto json_failure;
    if (!status_json_set_number(robj, "rssi_dbm", st.rssi_dbm)) goto json_failure;
    if (!status_json_set_number(robj, "csq_raw", st.csq_raw)) goto json_failure;
    if (!status_json_set_number(robj, "signal_bars", cellular_csq_to_bars(st.csq_raw)))
        goto json_failure;
    if (!status_json_set_number(robj, "ber", st.ber)) goto json_failure;
    if (!status_json_set_string(robj, "operator", st.operator_name)) goto json_failure;
    if (!status_json_set_string(robj, "access_tech", act_str(st.access_tech)))
        goto json_failure;
    if (!status_json_set_string(robj, "imei", st.imei)) goto json_failure;
    if (!status_json_set_string(robj, "iccid", st.iccid)) goto json_failure;
    if (!status_json_set_string(robj, "apn_active", st.apn_active)) goto json_failure;
    if (!status_json_set_boolean(robj, "ppp_connected", st.ppp_connected))
        goto json_failure;

    char ip[16] = "", nm[16] = "", gw[16] = "";
    if (st.ip_info.ip.addr) {
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&st.ip_info.ip));
        snprintf(nm, sizeof(nm), IPSTR, IP2STR(&st.ip_info.netmask));
        snprintf(gw, sizeof(gw), IPSTR, IP2STR(&st.ip_info.gw));
    }
    if (!status_json_set_string(robj, "ip", ip)) goto json_failure;
    if (!status_json_set_string(robj, "netmask", nm)) goto json_failure;
    if (!status_json_set_string(robj, "gateway", gw)) goto json_failure;

    return respond(resp, status, 200, res);

json_failure:
    json_value_free(res);
    return respond_err(resp, status, 500, "out of memory");
}

static esp_err_t cr_mqtt_bridge_status_get(char **resp, int *status)
{
    mqtt_bridge_status_t st;
    mqtt_bridge_get_status(&st);
    JSON_Value *res = json_value_init_object();
    if (!res) return respond_err(resp, status, 500, "out of memory");
    JSON_Object *o = json_value_get_object(res);
    if (!status_json_set_boolean(o, "enabled", st.enabled)) goto json_failure;
    if (!status_json_set_boolean(o, "broker_connected", st.broker_connected))
        goto json_failure;
    if (!status_json_set_string(o, "broker_uri", st.broker_uri)) goto json_failure;
    if (!status_json_set_string(o, "last_disconnect_reason", st.last_disconnect_reason))
        goto json_failure;
    if (!status_json_set_number(o, "uptime_s", st.uptime_s)) goto json_failure;
    if (!status_json_set_number(o, "rx_uplink_count", st.rx_uplink_count))
        goto json_failure;
    if (!status_json_set_number(o, "tx_publish_count", st.tx_publish_count))
        goto json_failure;
    if (!status_json_set_number(o, "publish_error_count", st.publish_error_count))
        goto json_failure;
    if (!status_json_set_number(o, "rx_subscribe_count", st.rx_subscribe_count))
        goto json_failure;
    if (!status_json_set_number(o, "tx_pullresp_count", st.tx_pullresp_count))
        goto json_failure;
    if (!status_json_set_number(o, "last_uplink_ms", (double)st.last_uplink_ms))
        goto json_failure;
    if (!status_json_set_number(o, "last_downlink_ms", (double)st.last_downlink_ms))
        goto json_failure;

    return respond(resp, status, 200, res);

json_failure:
    json_value_free(res);
    return respond_err(resp, status, 500, "out of memory");
}

static bool json_number_to_int_range(JSON_Object *o, const char *key,
                                     int min_v, int max_v, int *out)
{
    JSON_Value *v = json_object_get_value(o, key);
    if (!v || json_value_get_type(v) != JSONNumber) return false;
    double d = json_object_get_number(o, key);
    if (!isfinite(d) || floor(d) != d || d < (double)min_v || d > (double)max_v) return false;
    *out = (int)d;
    return true;
}

static esp_err_t cr_wireguard_get(char **resp, int *status)
{
    wireguard_config_t cfg;
    wireguard_config_load(&cfg);

    JSON_Value *res = json_value_init_object();
    JSON_Value *peer_v = json_value_init_object();
    JSON_Value *allowed_v = json_value_init_array();
    if (!res || !peer_v || !allowed_v) {
        json_value_free(res);
        json_value_free(peer_v);
        json_value_free(allowed_v);
        return respond_err(resp, status, 500, "out of memory");
    }

    JSON_Object *o = json_value_get_object(res);
    JSON_Object *p = json_value_get_object(peer_v);
    JSON_Array *arr = json_value_get_array(allowed_v);

    char local_pub[WIREGUARD_KEY_B64_BUF] = {0};
    if (cfg.private_key[0] != '\0') {
        (void)esp_wireguard_derive_public_key(cfg.private_key, local_pub);
    }

    json_object_set_boolean(o, "enabled", cfg.enabled);
    json_object_set_boolean(o, "private_key_set", cfg.private_key[0] != '\0');
    json_object_set_string(o, "public_key", local_pub);
    json_object_set_string(o, "address", cfg.address);
    json_object_set_number(o, "listen_port", cfg.listen_port);
    json_object_set_number(o, "mtu", cfg.mtu);

    json_object_set_string(p, "public_key", cfg.peer.public_key);
    json_object_set_boolean(p, "preshared_key_set", cfg.peer.preshared_key[0] != '\0');
    json_object_set_string(p, "endpoint", cfg.peer.endpoint);
    json_object_set_number(p, "port", cfg.peer.port);
    json_object_set_number(p, "persistent_keepalive", cfg.peer.persistent_keepalive);
    for (size_t i = 0; i < cfg.peer.allowed_ip_count; i++) {
        json_array_append_string(arr, cfg.peer.allowed_ips[i]);
    }

    json_object_set_value(p, "allowed_ips", allowed_v);
    json_object_set_value(o, "peer", peer_v);
    return respond(resp, status, 200, res);
}

static esp_err_t cr_wireguard_set(const char *body, char **resp, int *status)
{
    JSON_Value *in = json_parse_string(body);
    if (!in || json_value_get_type(in) != JSONObject) {
        json_value_free(in);
        return respond_err(resp, status, 400, "Invalid JSON");
    }
    JSON_Object *j = json_value_get_object(in);

    wireguard_config_t next;
    wireguard_config_load(&next);

    if (json_has(j, "enabled")) {
        if (json_value_get_type(json_object_get_value(j, "enabled")) != JSONBoolean) {
            json_value_free(in);
            return respond_err(resp, status, 400, "enabled must be boolean");
        }
        next.enabled = json_object_get_boolean(j, "enabled") != 0;
    }

    if (json_has(j, "private_key")) {
        JSON_Value *v = json_object_get_value(j, "private_key");
        if (json_value_get_type(v) != JSONString) {
            json_value_free(in);
            return respond_err(resp, status, 400, "private_key must be string");
        }
        const char *pk = json_value_get_string(v);
        if (pk && pk[0] != '\0') {
            if (strlen(pk) >= sizeof(next.private_key)) {
                json_value_free(in);
                return respond_err(resp, status, 400, "invalid private_key length");
            }
            strncpy(next.private_key, pk, sizeof(next.private_key) - 1);
            next.private_key[sizeof(next.private_key) - 1] = '\0';
        }
    }

    if (json_has(j, "address")) {
        JSON_Value *v = json_object_get_value(j, "address");
        if (json_value_get_type(v) != JSONString) {
            json_value_free(in);
            return respond_err(resp, status, 400, "address must be string");
        }
        const char *addr = json_value_get_string(v);
        if (strlen(addr) >= sizeof(next.address)) {
            json_value_free(in);
            return respond_err(resp, status, 400, "address too long");
        }
        strncpy(next.address, addr, sizeof(next.address) - 1);
        next.address[sizeof(next.address) - 1] = '\0';
    }

    if (json_has(j, "listen_port")) {
        int lp = 0;
        if (!json_number_to_int_range(j, "listen_port", 0, 65535, &lp)) {
            json_value_free(in);
            return respond_err(resp, status, 400, "listen_port must be integer 0..65535");
        }
        next.listen_port = (uint16_t)lp;
    }

    if (json_has(j, "mtu")) {
        int m = 0;
        if (!json_number_to_int_range(j, "mtu", WIREGUARD_MIN_MTU, WIREGUARD_MAX_MTU, &m)) {
            json_value_free(in);
            return respond_err(resp, status, 400, "mtu must be integer 1280..1420");
        }
        next.mtu = (uint16_t)m;
    }

    if (json_has(j, "peer")) {
        JSON_Value *pv = json_object_get_value(j, "peer");
        if (json_value_get_type(pv) != JSONObject) {
            json_value_free(in);
            return respond_err(resp, status, 400, "peer must be object");
        }
        JSON_Object *p = json_value_get_object(pv);

        if (json_has(p, "public_key")) {
            JSON_Value *v = json_object_get_value(p, "public_key");
            if (json_value_get_type(v) != JSONString) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.public_key must be string");
            }
            const char *s_ = json_value_get_string(v);
            if (strlen(s_) >= sizeof(next.peer.public_key)) {
                json_value_free(in);
                return respond_err(resp, status, 400, "invalid peer.public_key length");
            }
            strncpy(next.peer.public_key, s_, sizeof(next.peer.public_key) - 1);
            next.peer.public_key[sizeof(next.peer.public_key) - 1] = '\0';
        }

        if (json_has(p, "clear_preshared_key")) {
            JSON_Value *v = json_object_get_value(p, "clear_preshared_key");
            if (json_value_get_type(v) != JSONBoolean) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.clear_preshared_key must be boolean");
            }
            if (json_value_get_boolean(v)) {
                next.peer.preshared_key[0] = '\0';
            }
        }

        if (json_has(p, "preshared_key")) {
            JSON_Value *v = json_object_get_value(p, "preshared_key");
            JSON_Value_Type vt = json_value_get_type(v);
            if (vt == JSONNull) {
                next.peer.preshared_key[0] = '\0';
            } else if (vt == JSONString) {
                const char *psk = json_value_get_string(v);
                if (psk && psk[0] != '\0') {
                    if (strlen(psk) >= sizeof(next.peer.preshared_key)) {
                        json_value_free(in);
                        return respond_err(resp, status, 400, "invalid peer.preshared_key length");
                    }
                    strncpy(next.peer.preshared_key, psk, sizeof(next.peer.preshared_key) - 1);
                    next.peer.preshared_key[sizeof(next.peer.preshared_key) - 1] = '\0';
                }
            } else {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.preshared_key must be string or null");
            }
        }

        if (json_has(p, "endpoint")) {
            JSON_Value *v = json_object_get_value(p, "endpoint");
            if (json_value_get_type(v) != JSONString) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.endpoint must be string");
            }
            const char *ep = json_value_get_string(v);
            if (strlen(ep) >= sizeof(next.peer.endpoint)) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.endpoint too long");
            }
            strncpy(next.peer.endpoint, ep, sizeof(next.peer.endpoint) - 1);
            next.peer.endpoint[sizeof(next.peer.endpoint) - 1] = '\0';
        }

        if (json_has(p, "port")) {
            int port = 0;
            if (!json_number_to_int_range(p, "port", 1, 65535, &port)) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.port must be integer 1..65535");
            }
            next.peer.port = (uint16_t)port;
        }

        if (json_has(p, "persistent_keepalive")) {
            int ka = 0;
            if (!json_number_to_int_range(p, "persistent_keepalive", 0, 65535, &ka) ||
                (ka != 0 && ka < 5)) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.persistent_keepalive must be 0 or 5..65535");
            }
            next.peer.persistent_keepalive = (uint16_t)ka;
        }

        if (json_has(p, "allowed_ips")) {
            JSON_Value *av = json_object_get_value(p, "allowed_ips");
            if (json_value_get_type(av) != JSONArray) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.allowed_ips must be array");
            }
            JSON_Array *arr = json_value_get_array(av);
            size_t cnt = json_array_get_count(arr);
            if (cnt > WIREGUARD_MAX_ALLOWED_IPS) {
                json_value_free(in);
                return respond_err(resp, status, 400, "peer.allowed_ips max 8 entries");
            }
            next.peer.allowed_ip_count = 0;
            for (size_t i = 0; i < cnt; i++) {
                JSON_Value *item = json_array_get_value(arr, i);
                if (!item || json_value_get_type(item) != JSONString) {
                    json_value_free(in);
                    return respond_err(resp, status, 400, "peer.allowed_ips items must be strings");
                }
                const char *cidr = json_value_get_string(item);
                if (strlen(cidr) >= WIREGUARD_ADDR_BUF) {
                    json_value_free(in);
                    return respond_err(resp, status, 400, "CIDR entry too long");
                }
                strncpy(next.peer.allowed_ips[next.peer.allowed_ip_count], cidr, WIREGUARD_ADDR_BUF - 1);
                next.peer.allowed_ips[next.peer.allowed_ip_count][WIREGUARD_ADDR_BUF - 1] = '\0';
                next.peer.allowed_ip_count++;
            }
        }
    }

    json_value_free(in);

    char err_msg[96] = {0};
    if (!wireguard_config_validate(&next, err_msg, sizeof(err_msg))) {
        return respond_err(resp, status, 400, err_msg[0] ? err_msg : "invalid wireguard config");
    }

    if (wireguard_config_save(&next) != ESP_OK) {
        ESP_LOGE(TAG, "set wireguard: save failed");
        return respond_err(resp, status, 500, "save failed");
    }

    esp_err_t apply_err = wireguard_vpn_apply_config();
    if (apply_err != ESP_OK) {
        ESP_LOGE(TAG, "set wireguard: apply failed: %s", esp_err_to_name(apply_err));
        return respond_err(resp, status, 500, "apply failed");
    }

    char local_pub[WIREGUARD_KEY_B64_BUF] = {0};
    if (next.private_key[0] != '\0') {
        (void)esp_wireguard_derive_public_key(next.private_key, local_pub);
    }

    JSON_Value *r = json_value_init_object();
    if (!r) return respond_err(resp, status, 500, "out of memory");
    JSON_Object *ro = json_value_get_object(r);
    json_object_set_boolean(ro, "applied", true);
    json_object_set_string(ro, "public_key", local_pub);
    return respond(resp, status, 200, r);
}

static esp_err_t cr_wireguard_status_get(char **resp, int *status)
{
    wireguard_status_t st;
    wireguard_vpn_get_status(&st);
    JSON_Value *res = json_value_init_object();
    if (!res) return respond_err(resp, status, 500, "out of memory");
    JSON_Object *o = json_value_get_object(res);

    if (!status_json_set_boolean(o, "enabled", st.enabled)) goto json_failure;
    if (!status_json_set_string(o, "state", wireguard_vpn_state_str(st.state))) goto json_failure;
    if (!status_json_set_boolean(o, "peer_up", st.peer_up)) goto json_failure;
    if (!status_json_set_boolean(o, "time_synced", st.time_synced)) goto json_failure;
    if (!status_json_set_string(o, "interface_ip", st.interface_ip)) goto json_failure;
    if (!status_json_set_string(o, "public_key", st.public_key)) goto json_failure;
    if (!status_json_set_string(o, "endpoint", st.endpoint)) goto json_failure;
    if (!status_json_set_string(o, "endpoint_ip", st.endpoint_ip)) goto json_failure;
    if (!status_json_set_string(o, "uplink", st.uplink)) goto json_failure;
    if (!status_json_set_string(o, "routing_mode", st.routing_mode)) goto json_failure;
    if (!status_json_set_number(o, "last_handshake_epoch", (double)st.last_handshake_epoch)) goto json_failure;
    if (!status_json_set_number(o, "last_handshake_age_s", (double)st.last_handshake_age_s)) goto json_failure;
    if (!status_json_set_number(o, "uptime_s", (double)st.uptime_s)) goto json_failure;
    if (!status_json_set_number(o, "tx_bytes", (double)st.tx_bytes)) goto json_failure;
    if (!status_json_set_number(o, "rx_bytes", (double)st.rx_bytes)) goto json_failure;
    if (!status_json_set_number(o, "tx_packets", (double)st.tx_packets)) goto json_failure;
    if (!status_json_set_number(o, "rx_packets", (double)st.rx_packets)) goto json_failure;
    if (!status_json_set_number(o, "handshake_count", (double)st.handshake_count)) goto json_failure;
    if (!status_json_set_string(o, "last_error", st.last_error)) goto json_failure;

    return respond(resp, status, 200, res);

json_failure:
    json_value_free(res);
    return respond_err(resp, status, 500, "out of memory");
}

/* ---- 分发器（域 case 由 Task 2–6 插入）---- */

esp_err_t config_rpc_get(const char *domain, char **resp, int *status)
{
    if (!domain) return respond_err(resp, status, 400, "missing domain");
    if (strcmp(domain, "ntp") == 0) return cr_ntp_get(resp, status);
    if (strcmp(domain, "ethernet") == 0) {
        esp_err_t lock_err = ethernet_w5500_operation_begin();
        if (lock_err != ESP_OK) {
            return respond_err(resp, status, 500, "ethernet operation lock failed");
        }
        esp_err_t err = cr_eth_get(resp, status);
        ethernet_w5500_operation_end();
        return err;
    }
    if (strcmp(domain, "wifi") == 0) return cr_wifi_get(resp, status);
    if (strcmp(domain, "lora") == 0) return cr_lora_get(resp, status);
    if (strcmp(domain, "cellular") == 0) return cr_cellular_get(resp, status);
    if (strcmp(domain, "mqtt_bridge") == 0) return cr_mqtt_bridge_get(resp, status);
    if (strcmp(domain, "station") == 0) return cr_station_get(resp, status);
    if (strcmp(domain, "wireguard") == 0) return cr_wireguard_get(resp, status);
    if (strcmp(domain, "status") == 0) return cr_status_get(resp, status);
    if (strcmp(domain, "cellular_status") == 0) return cr_cellular_status_get(resp, status);
    if (strcmp(domain, "mqtt_bridge_status") == 0) return cr_mqtt_bridge_status_get(resp, status);
    if (strcmp(domain, "wireguard_status") == 0) return cr_wireguard_status_get(resp, status);
    /* CONFIG_RPC_GET_CASES */
    return respond_err(resp, status, 404, "unknown domain");
}

esp_err_t config_rpc_set(const char *domain, const char *body_json, char **resp, int *status)
{
    if (!domain) return respond_err(resp, status, 400, "missing domain");
    if (!body_json) return respond_err(resp, status, 400, "missing body");
    if (strcmp(domain, "ntp") == 0) return cr_ntp_set(body_json, resp, status);
    if (strcmp(domain, "ethernet") == 0) {
        esp_err_t lock_err = ethernet_w5500_operation_begin();
        if (lock_err != ESP_OK) {
            return respond_err(resp, status, 500, "ethernet operation lock failed");
        }
        esp_err_t err = cr_eth_set(body_json, resp, status);
        ethernet_w5500_operation_end();
        return err;
    }
    if (strcmp(domain, "wifi") == 0) return cr_wifi_set(body_json, resp, status);
    if (strcmp(domain, "lora") == 0) return cr_lora_set(body_json, resp, status);
    if (strcmp(domain, "cellular") == 0) return cr_cellular_set(body_json, resp, status);
    if (strcmp(domain, "mqtt_bridge") == 0) return cr_mqtt_bridge_set(body_json, resp, status);
    if (strcmp(domain, "station") == 0) return cr_station_set(body_json, resp, status);
    if (strcmp(domain, "wireguard") == 0) return cr_wireguard_set(body_json, resp, status);
    /* CONFIG_RPC_SET_CASES */
    return respond_err(resp, status, 404, "unknown domain");
}
