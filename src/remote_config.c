/* remote_config.c -- 独立 MQTT 远程配置通道。
 *
 * 与 mqtt_bridge 完全隔离：独立 esp_mqtt_client、独立配置文件、独立 client_id、
 * 独立 topic。订阅请求 topic，收到 RPC 信封后由专用 worker 鉴权并经 config_rpc
 * 读写配置 / 触发重启，把响应发布到响应 topic。
 *
 * 信封（请求）: {"request_id","auth","op":"get|set|restart","domain","data"}
 * 信封（响应）: {"request_id","code","domain","data"|null,"error"|null}
 * auth = 设备登录密码（auth_verify_password），非 broker 凭据。
 */

#include "remote_config.h"
#include "remote_config_settings.h"
#include "mqtt_memory_limits.h"
#include "config_rpc.h"
#include "auth.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_idf_version.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"

#include "mqtt_client.h"
/*
 * ESP-IDF 5.5.3 没有公开“持 client API 锁检查连接状态后再发布”的接口。
 * 本工程已在 platformio.ini 钉死该版本；周期状态需要 mqtt_client_priv.h 的
 * 递归 API 锁，保证连接代数最终检查与 publish 相对于 MQTT 回调不可分割。
 */
#include "mqtt_client_priv.h"
#include "parson.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 3)
#error "Remote Config 私有 MQTT 锁仅支持 ESP-IDF 5.5.3"
#endif

#ifdef CONFIG_MQTT_DISABLE_API_LOCKS
#error "Remote Config 周期状态原子发布要求启用 MQTT API 锁"
#endif

/*
 * 周期 tracker 依赖 msg_id 唯一归属。递增 ID 配合 ESP-MQTT 30 秒 outbox
 * 过期窗口；受本设备队列、单 worker 和网络吞吐约束，窗口内不可能产生
 * 65535 个活动消息，因此 16 位回绕不会与活动 outbox 冲突。
 */
#ifndef CONFIG_MQTT_MSG_ID_INCREMENTAL
#error "Remote Config 周期 outbox 跟踪要求 MQTT 使用递增消息 ID"
#endif

static const char *TAG = "remote_config";

/* 默认 topic 模板：/gd6/{user}/cfg/{req|resp}/{gw_id} */
#define TOPIC_REQ_FMT  "/gd6/%s/cfg/req/%s"
#define TOPIC_RESP_FMT "/gd6/%s/cfg/resp/%s"

#define RC_QUEUE_DEPTH       6
#define RC_MAX_PAYLOAD       4096   /* 超过则丢弃（典型配置远小于此） */
#define RC_STATUS_PERIOD_MS  60000

typedef enum {
    RC_MSG_REQUEST = 0,
    RC_MSG_CONNECTION_CHANGED,
} rc_msg_type_t;

typedef struct {
    rc_msg_type_t type;
    char         *payload;
    int           len;
} rc_msg_t;

typedef struct periodic_outbox_entry {
    int                           msg_id;
    struct periodic_outbox_entry *next;
} periodic_outbox_entry_t;

static struct {
    bool                      running;
    bool                      mqtt_started;

    remote_config_settings_t  cfg;
    char                      gateway_id[24];
    char                      topic_req[128];
    char                      topic_resp[128];

    char                     *ca_pem;
    char                     *client_cert_pem;
    char                     *client_key_pem;

    esp_mqtt_client_handle_t  mqtt;
    SemaphoreHandle_t         mqtt_mtx;     /* MQTT handle 生命周期 */
    periodic_outbox_entry_t  *periodic_outbox;
    periodic_outbox_entry_t  *periodic_publish_in_progress;
    bool                      periodic_publish_disconnected;

    QueueHandle_t             queue;
    TaskHandle_t              worker_task;
    volatile bool             worker_stop;
    SemaphoreHandle_t         worker_done;   /* worker gives this right before it exits */

    /* status counters under status_mtx */
    SemaphoreHandle_t         status_mtx;
    bool                      broker_connected;
    uint32_t                  connection_generation;
    int64_t                   connected_at_us;
    char                      last_disc_reason[64];
    uint32_t                  cnt_rx_request;
    uint32_t                  cnt_tx_response;
    uint32_t                  cnt_auth_fail;
    uint64_t                  last_request_ms;
    char                      last_op[16];
} s;

/* ---- utils ---- */
static uint64_t now_ms(void) { return (uint64_t)(esp_timer_get_time() / 1000); }
static void status_lock(void)   { if (s.status_mtx) xSemaphoreTake(s.status_mtx, portMAX_DELAY); }
static void status_unlock(void) { if (s.status_mtx) xSemaphoreGive(s.status_mtx); }
static void mqtt_lock(void)     { if (s.mqtt_mtx) xSemaphoreTake(s.mqtt_mtx, portMAX_DELAY); }
static void mqtt_unlock(void)   { if (s.mqtt_mtx) xSemaphoreGive(s.mqtt_mtx); }

/* 调用方必须持有 MQTT client 内部 API 锁；仅 MQTT task 未运行时允许 reset。 */
static void periodic_outbox_forget(int msg_id)
{
    periodic_outbox_entry_t **cursor = &s.periodic_outbox;
    while (*cursor) {
        periodic_outbox_entry_t *entry = *cursor;
        if (entry->msg_id == msg_id) {
            *cursor = entry->next;
            free(entry);
            return;
        }
        cursor = &entry->next;
    }
}

static void periodic_outbox_drop_all(esp_mqtt_client_handle_t mqtt)
{
    while (s.periodic_outbox) {
        periodic_outbox_entry_t *entry = s.periodic_outbox;
        s.periodic_outbox = entry->next;
        if (mqtt && mqtt->outbox &&
            outbox_delete(mqtt->outbox, entry->msg_id,
                          MQTT_MSG_TYPE_PUBLISH) != ESP_OK) {
            ESP_LOGD(TAG, "periodic outbox item already absent: id=%d",
                     entry->msg_id);
        }
        free(entry);
    }
}

static void periodic_outbox_reset(void)
{
    periodic_outbox_drop_all(NULL);
    free(s.periodic_publish_in_progress);
    s.periodic_publish_in_progress = NULL;
    s.periodic_publish_disconnected = false;
}

static void broker_connection_snapshot(bool *connected, uint32_t *generation)
{
    status_lock();
    *connected = s.broker_connected;
    *generation = s.connection_generation;
    status_unlock();
}

static bool broker_connection_matches(uint32_t expected_generation)
{
    bool matches;
    status_lock();
    matches = s.broker_connected &&
              (expected_generation == 0 ||
               s.connection_generation == expected_generation);
    status_unlock();
    return matches;
}

static bool tick_reached(TickType_t now, TickType_t deadline)
{
    return (int32_t)(now - deadline) >= 0;
}

static char *load_pem_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { ESP_LOGW(TAG, "PEM not found: %s", path); return NULL; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 32 * 1024) { ESP_LOGE(TAG, "PEM %s bad size %ld", path, sz); fclose(f); return NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t nread = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (nread != (size_t)sz) { free(buf); return NULL; }
    buf[sz] = '\0';
    return buf;
}

static esp_err_t load_gateway_id(char *id_str, size_t id_sz)
{
    JSON_Value *root = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (!root) { ESP_LOGE(TAG, "cannot parse global_conf.json"); return ESP_FAIL; }
    JSON_Object *o  = json_value_get_object(root);
    JSON_Object *gw = o ? json_object_get_object(o, "gateway_conf") : NULL;
    const char *gid = gw ? json_object_get_string(gw, "gateway_ID") : NULL;
    if (!gid || strlen(gid) == 0) { json_value_free(root); ESP_LOGE(TAG, "gateway_ID missing"); return ESP_FAIL; }
    strncpy(id_str, gid, id_sz - 1);
    id_str[id_sz - 1] = '\0';
    json_value_free(root);
    return ESP_OK;
}

/* ---- RPC handling (worker context) ---- */
static void publish_response(const char *json, uint32_t expected_generation)
{
    mqtt_lock();
    esp_mqtt_client_handle_t mqtt = s.mqtt;
    if (mqtt && broker_connection_matches(expected_generation)) {
        esp_mqtt_client_publish(mqtt, s.topic_resp, json, strlen(json), s.cfg.qos, 0);
        status_lock();
        s.cnt_tx_response++;
        status_unlock();
    } else {
        ESP_LOGW(TAG, "drop response: broker not connected");
    }
    mqtt_unlock();
}

static void publish_periodic_response_atomic(const char *json,
                                             uint32_t expected_generation)
{
    mqtt_lock();
    esp_mqtt_client_handle_t mqtt = s.mqtt;
    if (!mqtt) {
        ESP_LOGW(TAG, "drop periodic status: MQTT client unavailable");
        mqtt_unlock();
        return;
    }

    periodic_outbox_entry_t *pending = NULL;
    if (s.cfg.qos > 0) {
        pending = malloc(sizeof(*pending));
        if (!pending) {
            ESP_LOGE(TAG, "drop periodic status: outbox tracker allocation failed");
            mqtt_unlock();
            return;
        }
        pending->msg_id = 0;
        pending->next = NULL;
    }

    /*
     * MQTT task 在 CONNECTED/DISCONNECTED 回调期间持有同一递归 API 锁。
     * 锁内完成最终状态检查并保持到 publish 返回，其他任务上的连接回调只能
     * 发生在本次发布之后；publish 自身失败触发的嵌套断线回调会标记并清理
     * 已登记周期项，返回后再补删本次尚未登记的 pending 项。
     */
    MQTT_API_LOCK(mqtt);
    status_lock();
    bool publish_allowed = s.broker_connected &&
                           s.connection_generation == expected_generation &&
                           mqtt->state == MQTT_STATE_CONNECTED;
    status_unlock();

    if (publish_allowed) {
        s.periodic_publish_in_progress = pending;
        s.periodic_publish_disconnected = false;
        int msg_id = esp_mqtt_client_publish(
            mqtt, s.topic_resp, json, strlen(json), s.cfg.qos, 0);

        if (pending && msg_id >= 0 && !s.periodic_publish_disconnected) {
            pending->msg_id = msg_id;
            pending->next = s.periodic_outbox;
            s.periodic_outbox = pending;
            pending = NULL;
        } else if (pending && s.periodic_publish_disconnected &&
                   mqtt->mqtt_state.pending_msg_type == MQTT_MSG_TYPE_PUBLISH &&
                   mqtt->mqtt_state.pending_publish_qos == s.cfg.qos) {
            int failed_msg_id = mqtt->mqtt_state.pending_msg_id;
            if (outbox_delete(mqtt->outbox, failed_msg_id,
                              MQTT_MSG_TYPE_PUBLISH) != ESP_OK) {
                ESP_LOGE(TAG, "failed to delete disconnected periodic outbox item: id=%d",
                         failed_msg_id);
            }
        }
        s.periodic_publish_in_progress = NULL;
        s.periodic_publish_disconnected = false;
        free(pending);

        status_lock();
        s.cnt_tx_response++;
        status_unlock();
    } else {
        ESP_LOGW(TAG, "drop periodic status: connection generation changed");
        free(pending);
    }
    MQTT_API_UNLOCK(mqtt);
    mqtt_unlock();
}

static JSON_Status periodic_status_set_value(JSON_Object *object, const char *name,
                                             JSON_Value **value)
{
    if (!value || !*value) return JSONFailure;
    if (json_object_set_value(object, name, *value) == JSONSuccess) {
        *value = NULL;
        return JSONSuccess;
    }
    json_value_free(*value);
    *value = NULL;
    return JSONFailure;
}

static JSON_Status periodic_status_set_string(JSON_Object *object, const char *name,
                                              const char *value)
{
    JSON_Value *child = json_value_init_string(value);
    return periodic_status_set_value(object, name, &child);
}

static JSON_Status periodic_status_set_number(JSON_Object *object, const char *name,
                                              double value)
{
    JSON_Value *child = json_value_init_number(value);
    return periodic_status_set_value(object, name, &child);
}

static JSON_Status periodic_status_set_null(JSON_Object *object, const char *name)
{
    JSON_Value *child = json_value_init_null();
    return periodic_status_set_value(object, name, &child);
}

static char *build_periodic_status_message(void)
{
    char *status_json = NULL;
    int status = 500;
    esp_err_t rpc_err = config_rpc_get("status", &status_json, &status);
    JSON_Value *status_value = status_json ? json_parse_string(status_json) : NULL;
    bool success = rpc_err == ESP_OK && status == 200 && status_value &&
                   json_value_get_type(status_value) == JSONObject;

    const char *error_text = "status generation failed";
    if (!success && status_value && json_value_get_type(status_value) == JSONObject) {
        const char *rpc_error = json_object_get_string(
            json_value_get_object(status_value), "error");
        if (rpc_error && rpc_error[0]) error_text = rpc_error;
    }

    JSON_Value *root = json_value_init_object();
    JSON_Object *o = root ? json_value_get_object(root) : NULL;
    char *out = NULL;

    if (!o ||
        periodic_status_set_string(o, "request_id", "periodic-status") != JSONSuccess ||
        periodic_status_set_string(o, "domain", "periodic_status") != JSONSuccess) {
        goto cleanup;
    }

    if (success) {
        if (periodic_status_set_number(o, "code", 200) != JSONSuccess ||
            periodic_status_set_value(o, "data", &status_value) != JSONSuccess) {
            goto cleanup;
        }
        if (periodic_status_set_null(o, "error") != JSONSuccess) goto cleanup;
    } else {
        if (periodic_status_set_number(o, "code", 500) != JSONSuccess ||
            periodic_status_set_null(o, "data") != JSONSuccess ||
            periodic_status_set_string(o, "error", error_text) != JSONSuccess) {
            goto cleanup;
        }
    }

    out = json_serialize_to_string(root);

cleanup:
    if (!out) ESP_LOGE(TAG, "periodic status envelope build failed");
    free(status_json);
    if (status_value) json_value_free(status_value);
    if (root) json_value_free(root);
    return out;
}

static void publish_periodic_status(uint32_t expected_generation)
{
    if (!broker_connection_matches(expected_generation)) return;

    char *out = build_periodic_status_message();
    if (!out) return;
    publish_periodic_response_atomic(out, expected_generation);
    json_free_serialized_string(out);
}

static void subscribe_request_topic(uint32_t expected_generation)
{
    mqtt_lock();
    esp_mqtt_client_handle_t mqtt = s.mqtt;
    if (mqtt && broker_connection_matches(expected_generation)) {
        esp_mqtt_client_subscribe(mqtt, s.topic_req, s.cfg.qos);
    }
    mqtt_unlock();
}

static void handle_request(const char *payload)
{
    JSON_Value  *root = json_parse_string(payload);
    JSON_Object *reqo = root ? json_value_get_object(root) : NULL;

    JSON_Value  *respv = json_value_init_object();
    JSON_Object *respo = json_value_get_object(respv);

    char       *rj = NULL;      /* config_rpc 响应串 */
    int         st = 400;
    bool        reboot = false;
    const char *err_override = NULL;

    const char *request_id = reqo ? json_object_get_string(reqo, "request_id") : NULL;
    json_object_set_string(respo, "request_id", request_id ? request_id : "");

    if (!reqo) {
        st = 400; err_override = "invalid json";
    } else {
        const char *auth   = json_object_get_string(reqo, "auth");
        const char *op     = json_object_get_string(reqo, "op");
        const char *domain = json_object_get_string(reqo, "domain");

        status_lock();
        s.cnt_rx_request++;
        s.last_request_ms = now_ms();
        if (op) { strncpy(s.last_op, op, sizeof(s.last_op) - 1); s.last_op[sizeof(s.last_op) - 1] = '\0'; }
        status_unlock();

        if (!auth || !auth_verify_password(auth)) {
            status_lock(); s.cnt_auth_fail++; status_unlock();
            st = 401; err_override = "unauthorized";
        } else if (op && strcmp(op, "get") == 0) {
            config_rpc_get(domain, &rj, &st);
            if (domain) json_object_set_string(respo, "domain", domain);
        } else if (op && strcmp(op, "set") == 0) {
            const char *datastr; char *datatmp = NULL;
            JSON_Value *data_v = json_object_get_value(reqo, "data");
            if (data_v) { datatmp = json_serialize_to_string(data_v); datastr = datatmp ? datatmp : "{}"; }
            else datastr = "{}";
            config_rpc_set(domain, datastr, &rj, &st);
            if (datatmp) json_free_serialized_string(datatmp);
            if (domain) json_object_set_string(respo, "domain", domain);
        } else if (op && strcmp(op, "restart") == 0) {
            JSON_Object *data_o = json_object_get_object(reqo, "data");
            const char *type = data_o ? json_object_get_string(data_o, "type") : NULL;
            config_rpc_restart(type, &rj, &st, &reboot);
        } else {
            st = 404; err_override = "unknown op";
        }
    }

    json_object_set_number(respo, "code", st);
    JSON_Value *rjv = rj ? json_parse_string(rj) : NULL;
    if (st == 200) {
        json_object_set_value(respo, "data", rjv ? rjv : json_value_init_null());
        json_object_set_null(respo, "error");
    } else {
        const char *emsg = (rjv ? json_object_get_string(json_value_get_object(rjv), "error") : NULL);
        if (!emsg) emsg = err_override ? err_override : "error";
        json_object_set_string(respo, "error", emsg);
        json_object_set_null(respo, "data");
        if (rjv) json_value_free(rjv);
    }
    free(rj);

    char *out = json_serialize_to_string(respv);
    json_value_free(respv);
    if (root) json_value_free(root);
    if (out) { publish_response(out, 0); json_free_serialized_string(out); }

    /* op:restart,type:system -- 响应已发布，给 esp-mqtt 留 flush 时间后重启。 */
    if (reboot) { vTaskDelay(pdMS_TO_TICKS(800)); esp_restart(); }
}

static void worker_task(void *arg)
{
    (void)arg;
    rc_msg_t m;
    bool periodic_active = false;
    uint32_t seen_connection_generation = 0;
    TickType_t next_status_tick = 0;

    while (!s.worker_stop) {
        if (xQueueReceive(s.queue, &m, pdMS_TO_TICKS(500)) == pdTRUE) {
            if (m.type == RC_MSG_REQUEST) {
                handle_request(m.payload);
                free(m.payload);
            }
        }

        bool connected = false;
        uint32_t generation = 0;
        broker_connection_snapshot(&connected, &generation);
        if (!connected) {
            periodic_active = false;
            continue;
        }

        TickType_t now = xTaskGetTickCount();
        bool connection_changed = !periodic_active ||
                                  generation != seen_connection_generation;
        if (connection_changed ||
            tick_reached(now, next_status_tick)) {
            if (connection_changed) subscribe_request_topic(generation);
            publish_periodic_status(generation);
            periodic_active = true;
            seen_connection_generation = generation;
            next_status_tick = xTaskGetTickCount() +
                               pdMS_TO_TICKS(RC_STATUS_PERIOD_MS);
        }
    }
    ESP_LOGI(TAG, "worker task exiting");
    if (s.worker_done) xSemaphoreGive(s.worker_done);
    /* 完成信号只表示 worker 已结束业务处理。任务在这里稳定挂起，交由
     * remote_config_stop() 从外部删除；外部删除会同步释放栈，避免热重载时
     * Idle task 尚未回收旧栈便立即申请新栈。 */
    for (;;) {
        vTaskSuspend(NULL);
    }
}

/* ---- MQTT event handler（由 esp-mqtt task 在内部 API 锁下调用）---- */
static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    (void)handler_args; (void)base;
    esp_mqtt_event_handle_t ev = event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected");
        /* CONNECTED 回调早于 ESP-MQTT 重发 outbox，作为断线清理的最终防线。 */
        periodic_outbox_drop_all(ev->client);
        status_lock();
        if (!s.mqtt_started) {
            status_unlock();
            break;
        }
        s.broker_connected = true;
        s.connection_generation++;
        s.connected_at_us  = esp_timer_get_time();
        s.last_disc_reason[0] = '\0';
        status_unlock();
        rc_msg_t wake = { .type = RC_MSG_CONNECTION_CHANGED };
        if (!s.queue || xQueueSendToFront(s.queue, &wake, 0) != pdTRUE) {
            ESP_LOGW(TAG, "connection wake queue full; worker will poll state");
        }
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected");
        if (s.periodic_publish_in_progress) {
            s.periodic_publish_disconnected = true;
        }
        periodic_outbox_drop_all(ev->client);
        status_lock();
        s.broker_connected = false;
        if (s.last_disc_reason[0] == '\0')
            strncpy(s.last_disc_reason, "disconnected", sizeof(s.last_disc_reason) - 1);
        status_unlock();
        break;

    case MQTT_EVENT_PUBLISHED:
        /* ESP-MQTT 已在分发此事件前删除对应 outbox 项，这里只释放跟踪节点。 */
        periodic_outbox_forget(ev->msg_id);
        break;

    case MQTT_EVENT_DELETED:
        /* ESP-MQTT 已过期删除对应 outbox 项，避免 tracker 长期滞留。 */
        periodic_outbox_forget(ev->msg_id);
        break;

    case MQTT_EVENT_DATA: {
        if (!ev->data_len) break;
        /* 只处理单块完整消息；分片丢弃（典型配置 < 4 KB）。 */
        if (ev->current_data_offset != 0 || ev->total_data_len != ev->data_len) {
            ESP_LOGW(TAG, "request fragment ignored (%d/%d)", ev->data_len, ev->total_data_len);
            break;
        }
        if (ev->data_len > RC_MAX_PAYLOAD) { ESP_LOGW(TAG, "request too large (%d), dropped", ev->data_len); break; }
        char *buf = malloc(ev->data_len + 1);
        if (!buf) break;
        memcpy(buf, ev->data, ev->data_len);
        buf[ev->data_len] = '\0';
        rc_msg_t m = {
            .type = RC_MSG_REQUEST,
            .payload = buf,
            .len = ev->data_len,
        };
        if (!s.queue || xQueueSend(s.queue, &m, 0) != pdTRUE) {
            free(buf);
            ESP_LOGW(TAG, "request queue full; dropped");
        }
        break;
    }

    case MQTT_EVENT_ERROR:
        if (ev->error_handle) {
            status_lock();
            snprintf(s.last_disc_reason, sizeof(s.last_disc_reason), "err type=%d tls=%d sock=%d",
                     ev->error_handle->error_type,
                     ev->error_handle->esp_tls_last_esp_err,
                     ev->error_handle->esp_transport_sock_errno);
            status_unlock();
        }
        ESP_LOGW(TAG, "MQTT error");
        break;

    default:
        break;
    }
}

/* ---- esp-mqtt setup ---- */
static bool uri_uses_tls(const char *uri)
{
    return uri && (strncmp(uri, "mqtts://", 8) == 0 || strncmp(uri, "wss://", 6) == 0);
}

static esp_err_t start_mqtt(void)
{
    if (s.cfg.broker_uri[0] == '\0') {
        ESP_LOGE(TAG, "no broker_uri configured; channel will not start MQTT");
        return ESP_FAIL;
    }

    char client_id_buf[80];
    const char *client_id;
    if (s.cfg.client_id[0]) {
        client_id = s.cfg.client_id;
    } else {
        snprintf(client_id_buf, sizeof(client_id_buf), "%s-cfg", s.gateway_id);
        client_id = client_id_buf;
    }

    esp_mqtt_client_config_t cfg = {0};
    cfg.broker.address.uri = s.cfg.broker_uri;
    cfg.credentials.client_id = client_id;
    cfg.credentials.username  = s.cfg.username[0] ? s.cfg.username : NULL;
    if (s.cfg.password[0]) cfg.credentials.authentication.password = s.cfg.password;
    cfg.session.keepalive             = s.cfg.keepalive;
    cfg.session.disable_clean_session = !s.cfg.clean_session;
    cfg.network.reconnect_timeout_ms  = 5000;
    cfg.network.timeout_ms            = 10000;
    cfg.task.priority   = 5;
    cfg.task.stack_size = 6144;
    cfg.buffer.size     = 8192;
    cfg.buffer.out_size = 4096;
    cfg.outbox.limit = GD6_MQTT_OUTBOX_LIMIT_BYTES;

    if (uri_uses_tls(s.cfg.broker_uri)) {
        if (s.cfg.tls.use_bundle) {
            cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
        } else {
            s.ca_pem = load_pem_file(REMOTE_CONFIG_CA_PATH);
            if (!s.ca_pem) { ESP_LOGE(TAG, "tls use_bundle=false but %s not loadable", REMOTE_CONFIG_CA_PATH); return ESP_FAIL; }
            cfg.broker.verification.certificate     = s.ca_pem;
            cfg.broker.verification.certificate_len = 0;
        }
        if (s.cfg.tls.client_auth) {
            s.client_cert_pem = load_pem_file(REMOTE_CONFIG_CLIENT_CRT_PATH);
            s.client_key_pem  = load_pem_file(REMOTE_CONFIG_CLIENT_KEY_PATH);
            if (!s.client_cert_pem || !s.client_key_pem) { ESP_LOGE(TAG, "client_auth=true but cert/key not loadable"); return ESP_FAIL; }
            cfg.credentials.authentication.certificate     = s.client_cert_pem;
            cfg.credentials.authentication.certificate_len = 0;
            cfg.credentials.authentication.key             = s.client_key_pem;
            cfg.credentials.authentication.key_len         = 0;
        }
    }

    mqtt_lock();
    /* start 不继承上一代 client 的任何周期 outbox 所有权。 */
    periodic_outbox_reset();
    s.mqtt = esp_mqtt_client_init(&cfg);
    if (!s.mqtt) {
        mqtt_unlock();
        ESP_LOGE(TAG, "esp_mqtt_client_init failed");
        return ESP_FAIL;
    }
    esp_err_t e = esp_mqtt_client_register_event(s.mqtt, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "register_event: %s", esp_err_to_name(e));
        esp_mqtt_client_destroy(s.mqtt);
        s.mqtt = NULL;
        mqtt_unlock();
        return e;
    }

    status_lock();
    s.mqtt_started = true;
    status_unlock();
    e = esp_mqtt_client_start(s.mqtt);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "client_start: %s", esp_err_to_name(e));
        status_lock();
        s.mqtt_started = false;
        status_unlock();
        esp_mqtt_client_destroy(s.mqtt);
        s.mqtt = NULL;
        mqtt_unlock();
        return e;
    }
    mqtt_unlock();
    ESP_LOGI(TAG, "MQTT client started, broker=%s topic_req=%s topic_resp=%s", s.cfg.broker_uri, s.topic_req, s.topic_resp);
    return ESP_OK;
}

static void stop_mqtt(void)
{
    status_lock();
    s.mqtt_started = false;
    s.broker_connected = false;
    status_unlock();

    mqtt_lock();
    if (s.mqtt) {
        esp_mqtt_client_stop(s.mqtt);
        esp_mqtt_client_destroy(s.mqtt);
        s.mqtt = NULL;
    }
    periodic_outbox_reset();
    mqtt_unlock();
    free(s.ca_pem);          s.ca_pem = NULL;
    free(s.client_cert_pem); s.client_cert_pem = NULL;
    free(s.client_key_pem);  s.client_key_pem = NULL;
}

/* ---- public API ---- */
esp_err_t remote_config_start(void)
{
    if (s.running) { ESP_LOGW(TAG, "already running"); return ESP_ERR_INVALID_STATE; }
    if (s.worker_task) {
        ESP_LOGE(TAG, "previous worker has not been reaped");
        return ESP_ERR_INVALID_STATE;
    }

    if (!s.status_mtx) {
        s.status_mtx = xSemaphoreCreateMutex();
        if (!s.status_mtx) return ESP_ERR_NO_MEM;
    }
    if (!s.mqtt_mtx) {
        s.mqtt_mtx = xSemaphoreCreateMutex();
        if (!s.mqtt_mtx) return ESP_ERR_NO_MEM;
    }

    remote_config_settings_t cfg = {0};
    remote_config_settings_load(&cfg);
    s.cfg = cfg;
    s.running = true;

    if (!s.cfg.enabled) {
        ESP_LOGI(TAG, "config.enabled=false; channel loaded but not started");
        return ESP_OK;
    }

    if (load_gateway_id(s.gateway_id, sizeof(s.gateway_id)) != ESP_OK) {
        ESP_LOGE(TAG, "cannot read gateway_ID; channel cannot start");
        s.running = false;
        return ESP_FAIL;
    }

    const char *user = s.cfg.username[0] ? s.cfg.username : "default";
    if (s.cfg.topic_req[0])  snprintf(s.topic_req,  sizeof(s.topic_req),  "%s", s.cfg.topic_req);
    else                     snprintf(s.topic_req,  sizeof(s.topic_req),  TOPIC_REQ_FMT,  user, s.gateway_id);
    if (s.cfg.topic_resp[0]) snprintf(s.topic_resp, sizeof(s.topic_resp), "%s", s.cfg.topic_resp);
    else                     snprintf(s.topic_resp, sizeof(s.topic_resp), TOPIC_RESP_FMT, user, s.gateway_id);

    if (!s.queue) {
        s.queue = xQueueCreate(RC_QUEUE_DEPTH, sizeof(rc_msg_t));
        if (!s.queue) { ESP_LOGE(TAG, "queue create failed"); s.running = false; return ESP_ERR_NO_MEM; }
    }
    if (!s.worker_done) {
        s.worker_done = xSemaphoreCreateBinary();
        if (!s.worker_done) { ESP_LOGE(TAG, "worker_done sem create failed"); s.running = false; return ESP_ERR_NO_MEM; }
    }
    xSemaphoreTake(s.worker_done, 0);   /* clear any stale completion signal */
    s.worker_stop = false;
    TaskHandle_t worker_task_handle = NULL;
    BaseType_t worker_ok = xTaskCreatePinnedToCore(
        worker_task, "rc_worker", 8192, NULL, 5,
        &worker_task_handle, tskNO_AFFINITY);
    if (worker_ok != pdPASS) {
        ESP_LOGE(TAG, "worker spawn failed: internal_free=%lu largest=%lu",
                 (unsigned long)heap_caps_get_free_size(
                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        s.running = false;
        return ESP_ERR_NO_MEM;
    }
    s.worker_task = worker_task_handle;

    if (start_mqtt() != ESP_OK) {
        ESP_LOGW(TAG, "MQTT start failed; worker idle until config fixed");
    }

    ESP_LOGI(TAG, "remote_config started; gw_id=%s", s.gateway_id);
    return ESP_OK;
}

esp_err_t remote_config_stop(void)
{
    if (!s.running && !s.worker_task) return ESP_OK;

    esp_err_t result = ESP_OK;

    stop_mqtt();   /* 先停 mqtt，事件回调不再入队 */
    s.running = false;

    if (s.worker_task) {
        TaskHandle_t worker_task = s.worker_task;
        s.worker_stop = true;
        /* Worker may be mid config_rpc_restart("lora") which blocks up to ~30s;
         * wait deterministically for it to signal completion before draining. */
        const TickType_t wait_limit = pdMS_TO_TICKS(31000);
        TickType_t wait_started = xTaskGetTickCount();
        if (!s.worker_done ||
            xSemaphoreTake(s.worker_done, wait_limit) != pdTRUE) {
            result = ESP_ERR_TIMEOUT;
        } else {
            /* worker 在发出完成信号后才进入挂起态；确认它已不再运行，随后从
             * 调用者上下文删除，使旧栈在创建下一代 worker 前完成释放。 */
            while (eTaskGetState(worker_task) != eSuspended) {
                if ((xTaskGetTickCount() - wait_started) >= wait_limit) {
                    result = ESP_ERR_TIMEOUT;
                    break;
                }
                vTaskDelay(1);
            }
        }
        if (result == ESP_OK) {
            vTaskDelete(worker_task);
            s.worker_task = NULL;
        }
    }

    if (result != ESP_OK) {
        ESP_LOGE(TAG, "worker did not stop within 31 seconds");
        return result;
    }
    /* 清空残留请求 */
    if (s.queue) {
        rc_msg_t m;
        while (xQueueReceive(s.queue, &m, 0) == pdTRUE) {
            if (m.type == RC_MSG_REQUEST) free(m.payload);
        }
    }

    ESP_LOGI(TAG, "remote_config stopped");
    return result;
}

esp_err_t remote_config_apply_config(void)
{
    esp_err_t stop_err = remote_config_stop();
    if (stop_err != ESP_OK)
        return stop_err;
    return remote_config_start();
}

esp_err_t remote_config_get_status(remote_config_status_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    out->enabled = s.cfg.enabled;
    strncpy(out->broker_uri, s.cfg.broker_uri, sizeof(out->broker_uri) - 1);
    if (!s.status_mtx) return ESP_OK;

    status_lock();
    out->broker_connected = s.broker_connected;
    strncpy(out->last_disconnect_reason, s.last_disc_reason, sizeof(out->last_disconnect_reason) - 1);
    if (s.broker_connected && s.connected_at_us > 0)
        out->uptime_s = (uint32_t)((esp_timer_get_time() - s.connected_at_us) / 1000000);
    out->rx_request_count  = s.cnt_rx_request;
    out->tx_response_count = s.cnt_tx_response;
    out->auth_fail_count   = s.cnt_auth_fail;
    out->last_request_ms   = s.last_request_ms;
    strncpy(out->last_op, s.last_op, sizeof(out->last_op) - 1);
    status_unlock();
    return ESP_OK;
}
