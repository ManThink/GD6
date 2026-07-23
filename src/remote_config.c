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
#include "config_rpc.h"
#include "auth.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_crt_bundle.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"

#include "mqtt_client.h"
#include "parson.h"

static const char *TAG = "remote_config";

/* 默认 topic 模板：/gdx61/{user}/cfg/{req|resp}/{gw_id} */
#define TOPIC_REQ_FMT  "/gdx61/%s/cfg/req/%s"
#define TOPIC_RESP_FMT "/gdx61/%s/cfg/resp/%s"

#define RC_QUEUE_DEPTH   6
#define RC_MAX_PAYLOAD   4096   /* 超过则丢弃（典型配置远小于此） */

typedef struct { char *payload; int len; } rc_msg_t;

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

    QueueHandle_t             queue;
    TaskHandle_t              worker_task;
    volatile bool             worker_stop;
    SemaphoreHandle_t         worker_done;   /* worker gives this right before it exits */

    /* status counters under status_mtx */
    SemaphoreHandle_t         status_mtx;
    bool                      broker_connected;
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
static void publish_response(const char *json)
{
    if (s.mqtt && s.broker_connected) {
        esp_mqtt_client_publish(s.mqtt, s.topic_resp, json, strlen(json), s.cfg.qos, 0);
        status_lock(); s.cnt_tx_response++; status_unlock();
    } else {
        ESP_LOGW(TAG, "drop response: broker not connected");
    }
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
    if (out) { publish_response(out); json_free_serialized_string(out); }

    /* op:restart,type:system -- 响应已发布，给 esp-mqtt 留 flush 时间后重启。 */
    if (reboot) { vTaskDelay(pdMS_TO_TICKS(800)); esp_restart(); }
}

static void worker_task(void *arg)
{
    (void)arg;
    rc_msg_t m;
    while (!s.worker_stop) {
        if (xQueueReceive(s.queue, &m, pdMS_TO_TICKS(500)) == pdTRUE) {
            handle_request(m.payload);
            free(m.payload);
        }
    }
    s.worker_task = NULL;
    ESP_LOGI(TAG, "worker task exiting");
    if (s.worker_done) xSemaphoreGive(s.worker_done);
    vTaskDelete(NULL);
}

/* ---- MQTT event handler (esp-mqtt task context: only enqueue) ---- */
static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    (void)handler_args; (void)base;
    esp_mqtt_event_handle_t ev = event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected");
        status_lock();
        s.broker_connected = true;
        s.connected_at_us  = esp_timer_get_time();
        s.last_disc_reason[0] = '\0';
        status_unlock();
        esp_mqtt_client_subscribe(s.mqtt, s.topic_req, s.cfg.qos);
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected");
        status_lock();
        s.broker_connected = false;
        if (s.last_disc_reason[0] == '\0')
            strncpy(s.last_disc_reason, "disconnected", sizeof(s.last_disc_reason) - 1);
        status_unlock();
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
        rc_msg_t m = { buf, ev->data_len };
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

    s.mqtt = esp_mqtt_client_init(&cfg);
    if (!s.mqtt) { ESP_LOGE(TAG, "esp_mqtt_client_init failed"); return ESP_FAIL; }
    esp_err_t e = esp_mqtt_client_register_event(s.mqtt, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    if (e != ESP_OK) { ESP_LOGE(TAG, "register_event: %s", esp_err_to_name(e)); esp_mqtt_client_destroy(s.mqtt); s.mqtt = NULL; return e; }
    e = esp_mqtt_client_start(s.mqtt);
    if (e != ESP_OK) { ESP_LOGE(TAG, "client_start: %s", esp_err_to_name(e)); esp_mqtt_client_destroy(s.mqtt); s.mqtt = NULL; return e; }
    s.mqtt_started = true;
    ESP_LOGI(TAG, "MQTT client started, broker=%s topic_req=%s topic_resp=%s", s.cfg.broker_uri, s.topic_req, s.topic_resp);
    return ESP_OK;
}

static void stop_mqtt(void)
{
    if (s.mqtt) {
        esp_mqtt_client_stop(s.mqtt);
        esp_mqtt_client_destroy(s.mqtt);
        s.mqtt = NULL;
    }
    s.mqtt_started = false;
    free(s.ca_pem);          s.ca_pem = NULL;
    free(s.client_cert_pem); s.client_cert_pem = NULL;
    free(s.client_key_pem);  s.client_key_pem = NULL;
    s.broker_connected = false;
}

/* ---- public API ---- */
esp_err_t remote_config_start(void)
{
    if (s.running) { ESP_LOGW(TAG, "already running"); return ESP_ERR_INVALID_STATE; }

    if (!s.status_mtx) {
        s.status_mtx = xSemaphoreCreateMutex();
        if (!s.status_mtx) return ESP_ERR_NO_MEM;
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
    if (xTaskCreatePinnedToCore(worker_task, "rc_worker", 8192, NULL, 5, &s.worker_task, tskNO_AFFINITY) != pdPASS) {
        ESP_LOGE(TAG, "worker spawn failed");
        s.running = false;
        return ESP_FAIL;
    }

    if (start_mqtt() != ESP_OK) {
        ESP_LOGW(TAG, "MQTT start failed; worker idle until config fixed");
    }

    ESP_LOGI(TAG, "remote_config started; gw_id=%s", s.gateway_id);
    return ESP_OK;
}

esp_err_t remote_config_stop(void)
{
    if (!s.running) return ESP_OK;

    stop_mqtt();   /* 先停 mqtt，事件回调不再入队 */

    if (s.worker_task) {
        s.worker_stop = true;
        /* Worker may be mid config_rpc_restart("lora") which blocks up to ~30s;
         * wait deterministically for it to signal completion before draining. */
        if (s.worker_done) xSemaphoreTake(s.worker_done, pdMS_TO_TICKS(31000));
    }
    /* 清空残留请求 */
    if (s.queue) {
        rc_msg_t m;
        while (xQueueReceive(s.queue, &m, 0) == pdTRUE) free(m.payload);
    }

    s.running = false;
    ESP_LOGI(TAG, "remote_config stopped");
    return ESP_OK;
}

esp_err_t remote_config_apply_config(void)
{
    remote_config_stop();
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
