/* mqtt_bridge.c -- Local interception bridge between Semtech UDP packet
 * forwarder and an MQTT broker.
 *
 * Architecture:
 *   packet_forwarder talks UDP to 127.0.0.1:1700 (PUSH_DATA) and 127.0.0.1:1701
 *   (PULL_DATA / PULL_RESP). Two worker tasks loop on recvfrom() of those
 *   sockets. Uplink: strip 12-byte Semtech header, publish JSON payload to
 *   /gd6/{username}/ns/up/gw/{gw_id}. Downlink: MQTT event handler wraps the
 *   raw txpk object and builds a 4-byte PULL_RESP header, then sendto()s it to
 *   the most recent PULL_DATA source address (captured under critical section).
 *
 *   The pkt_fwd code itself is left untouched except for one weak hook called
 *   at the tail of parse_gateway_configuration(); the strong symbol is defined
 *   here. When the bridge is enabled, the hook overwrites pkt_fwd's serv_addr
 *   / serv_port_up / serv_port_down to 127.0.0.1 / local_port_up / local_port_dn
 *   so the existing pkt_fwd UDP code transparently talks to us.
 */

#include "mqtt_bridge.h"
#include "mqtt_memory_limits.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"

#include "mqtt_client.h"

#include "parson.h"

static const char *TAG = "mqtt_bridge";

/* --------------------------------------------------------------------------
 * Constants & protocol identifiers (mirrors lora_pkt_fwd.c)
 * -------------------------------------------------------------------------- */
#define PKT_PUSH_DATA   0
#define PKT_PUSH_ACK    1
#define PKT_PULL_DATA   2
#define PKT_PULL_RESP   3
#define PKT_PULL_ACK    4
#define PKT_TX_ACK      5
#define PROTOCOL_VERSION 2

#define SEMTECH_DATA_HEADER_SIZE      12
#define SEMTECH_PULL_RESP_HEADER_SIZE 4
#define UDP_RX_BUFSIZE                 4096        /* per-recv buffer */

static const char PULL_RESP_JSON_PREFIX[] = "{\"txpk\":";
static const char PULL_RESP_JSON_SUFFIX[] = "}";

typedef enum {
    PULL_RESP_BUILD_OK = 0,
    PULL_RESP_BUILD_INVALID_JSON,
    PULL_RESP_BUILD_NO_MEMORY,
    PULL_RESP_BUILD_TOO_LARGE,
} pull_resp_build_result_t;

/* topics: /gd6/{username}/ns/{up|dn}/gw/{gateway_id} */
#define TOPIC_UP_FMT    "/gd6/%s/ns/up/gw/%s"
#define TOPIC_DN_FMT    "/gd6/%s/ns/dn/gw/%s"

/* --------------------------------------------------------------------------
 * Module state
 * -------------------------------------------------------------------------- */
static struct {
    /* runtime */
    bool                    running;
    bool                    udp_started;
    bool                    mqtt_started;

    /* config snapshot (loaded at start, immutable until restart) */
    mqtt_bridge_config_t    cfg;
    char                    gateway_id[24];     /* hex string from global_conf.json */
    uint64_t                gateway_mac;        /* parsed uint64 */
    char                    topic_up[128];
    char                    topic_dn[128];

    /* TLS PEM buffers; kept alive for the lifetime of the mqtt client */
    char                   *ca_pem;
    char                   *client_cert_pem;
    char                   *client_key_pem;

    /* UDP server */
    int                     sock_up;            /* recv PUSH_DATA, send PUSH_ACK */
    int                     sock_dn;            /* recv PULL_DATA, send PULL_ACK / PULL_RESP */
    TaskHandle_t            task_up;
    TaskHandle_t            task_dn;
    volatile bool           udp_stop;           /* shutdown flag for worker tasks */

    /* MQTT */
    esp_mqtt_client_handle_t mqtt;

    /* downlink source state (saved from latest PULL_DATA, read by MQTT event) */
    portMUX_TYPE            dn_lock;
    bool                    dn_src_valid;
    struct sockaddr_in      dn_src;
    uint32_t                dn_last_seen_ms;

    /* status counters under status_mtx */
    SemaphoreHandle_t       status_mtx;
    bool                    broker_connected;
    int64_t                 connected_at_us;
    char                    last_disc_reason[64];
    uint32_t                cnt_rx_uplink;
    uint32_t                cnt_tx_publish;
    uint32_t                cnt_publish_err;
    uint32_t                cnt_rx_subscribe;
    uint32_t                cnt_tx_pullresp;
    uint64_t                last_uplink_ms;
    uint64_t                last_downlink_ms;
} s = {
    .dn_lock = portMUX_INITIALIZER_UNLOCKED,
    .sock_up = -1,
    .sock_dn = -1,
};

/* --------------------------------------------------------------------------
 * Small utilities
 * -------------------------------------------------------------------------- */
static uint64_t now_ms(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000);
}

static void status_lock(void)   { if (s.status_mtx) xSemaphoreTake(s.status_mtx, portMAX_DELAY); }
static void status_unlock(void) { if (s.status_mtx) xSemaphoreGive(s.status_mtx); }

static pull_resp_build_result_t build_pull_resp(const char *payload,
                                                size_t payload_len,
                                                uint16_t token,
                                                uint8_t **pkt_out,
                                                size_t *pkt_len_out)
{
    const size_t prefix_len = sizeof(PULL_RESP_JSON_PREFIX) - 1;
    const size_t suffix_len = sizeof(PULL_RESP_JSON_SUFFIX) - 1;
    const size_t fixed_len = SEMTECH_PULL_RESP_HEADER_SIZE + prefix_len + suffix_len;

    if (!payload || payload_len == 0 || !pkt_out || !pkt_len_out) {
        return PULL_RESP_BUILD_INVALID_JSON;
    }
    *pkt_out = NULL;
    *pkt_len_out = 0;
    if (payload_len > SIZE_MAX - fixed_len - 1) {
        return PULL_RESP_BUILD_TOO_LARGE;
    }

    size_t pkt_len = fixed_len + payload_len;
    uint8_t *pkt = malloc(pkt_len + 1);
    if (!pkt) {
        return PULL_RESP_BUILD_NO_MEMORY;
    }

    pkt[0] = PROTOCOL_VERSION;
    pkt[1] = (uint8_t)((token >> 8) & 0xff);
    pkt[2] = (uint8_t)(token & 0xff);
    pkt[3] = PKT_PULL_RESP;

    size_t json_offset = SEMTECH_PULL_RESP_HEADER_SIZE;
    memcpy(pkt + json_offset, PULL_RESP_JSON_PREFIX, prefix_len);
    json_offset += prefix_len;
    memcpy(pkt + json_offset, payload, payload_len);
    json_offset += payload_len;
    memcpy(pkt + json_offset, PULL_RESP_JSON_SUFFIX, suffix_len);
    pkt[pkt_len] = '\0';

    JSON_Value *root = json_parse_string(
        (const char *)(pkt + SEMTECH_PULL_RESP_HEADER_SIZE));
    JSON_Object *root_obj = root ? json_value_get_object(root) : NULL;
    JSON_Object *txpk_obj = root_obj ? json_object_get_object(root_obj, "txpk") : NULL;
    if (!txpk_obj) {
        json_value_free(root);
        free(pkt);
        return PULL_RESP_BUILD_INVALID_JSON;
    }
    json_value_free(root);

    *pkt_out = pkt;
    *pkt_len_out = pkt_len;
    return PULL_RESP_BUILD_OK;
}

/* Read entire file into a NUL-terminated heap buffer (PEM needs the '\0'
 * because esp-mqtt determines PEM length via strlen when *_len == 0). */
static char *load_pem_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGW(TAG, "PEM not found: %s", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 32 * 1024) {
        ESP_LOGE(TAG, "PEM %s has bad size %ld", path, sz);
        fclose(f);
        return NULL;
    }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t nread = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (nread != (size_t)sz) { free(buf); return NULL; }
    buf[sz] = '\0';
    return buf;
}

/* Pull the gateway_ID hex string out of /spiffs/global_conf.json and parse it
 * into a uint64 MAC (matches the way lora_pkt_fwd.c builds net_mac_h/l). */
static esp_err_t load_gateway_id(char *id_str, size_t id_sz, uint64_t *mac_out)
{
    JSON_Value *root = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (!root) {
        ESP_LOGE(TAG, "cannot parse /spiffs/global_conf.json");
        return ESP_FAIL;
    }
    JSON_Object *o  = json_value_get_object(root);
    JSON_Object *gw = o ? json_object_get_object(o, "gateway_conf") : NULL;
    const char *gid = gw ? json_object_get_string(gw, "gateway_ID") : NULL;
    if (!gid || strlen(gid) == 0) {
        json_value_free(root);
        ESP_LOGE(TAG, "gateway_ID missing");
        return ESP_FAIL;
    }
    strncpy(id_str, gid, id_sz - 1);
    id_str[id_sz - 1] = '\0';

    /* hex -> uint64 (sscanf %llx works under newlib) */
    uint64_t v = 0;
    sscanf(gid, "%llx", &v);
    *mac_out = v;

    json_value_free(root);
    return ESP_OK;
}

/* --------------------------------------------------------------------------
 * Packet forwarder hook (strong symbol matching the weak decl in
 * lora_pkt_fwd.c). Called at the tail of parse_gateway_configuration() so we
 * can transparently retarget pkt_fwd's UDP to 127.0.0.1:bridge.
 *
 * We only overwrite when the bridge config says enabled=true and we have a
 * running bridge -- otherwise pkt_fwd talks straight to the configured LNS. */
void pkt_fwd_target_override_hook(char *serv_addr, char *serv_port_up, char *serv_port_down)
{
    if (!s.running || !s.cfg.enabled) {
        ESP_LOGI(TAG, "hook: bridge inactive, leaving pkt_fwd target as-is");
        return;
    }
    if (serv_addr)      { strncpy(serv_addr,      "127.0.0.1", 63); serv_addr[63] = '\0'; }
    if (serv_port_up)   snprintf(serv_port_up,   8, "%d", s.cfg.local_port_up);
    if (serv_port_down) snprintf(serv_port_down, 8, "%d", s.cfg.local_port_dn);
    ESP_LOGI(TAG, "hook: pkt_fwd retargeted -> 127.0.0.1:%d/%d",
             s.cfg.local_port_up, s.cfg.local_port_dn);
}

/* --------------------------------------------------------------------------
 * Bridge UDP -> MQTT (uplink) worker
 *
 * Recv PUSH_DATA on sock_up, immediately ACK so pkt_fwd's 100 ms timeout
 * doesn't fire, then publish the payload JSON to /gd6/{username}/ns/up/gw/{gw_id}. */
static void udp_up_task(void *arg)
{
    (void)arg;
    uint8_t *buf = heap_caps_malloc(UDP_RX_BUFSIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) { ESP_LOGE(TAG, "udp_up: out of memory"); vTaskDelete(NULL); return; }

    while (!s.udp_stop) {
        struct sockaddr_in src = {0};
        socklen_t          sl  = sizeof(src);
        int n = recvfrom(s.sock_up, buf, UDP_RX_BUFSIZE, 0,
                         (struct sockaddr *)&src, &sl);
        if (n < 0) {
            if (s.udp_stop) break;
            /* recv() returns -1 with errno=EBADF when we close the socket
             * during shutdown -- just exit. */
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (n < SEMTECH_DATA_HEADER_SIZE) continue;

        uint8_t version = buf[0];
        uint8_t pkt_id  = buf[3];
        if (version != PROTOCOL_VERSION) {
            ESP_LOGW(TAG, "udp_up: unknown protocol version %u", version);
            continue;
        }

        if (pkt_id == PKT_PUSH_DATA) {
            /* Ack first (preserve token bytes 1-2, set type=PUSH_ACK, keep MAC unused). */
            uint8_t ack[4] = { PROTOCOL_VERSION, buf[1], buf[2], PKT_PUSH_ACK };
            sendto(s.sock_up, ack, sizeof(ack), 0, (struct sockaddr *)&src, sl);

            status_lock();
            s.cnt_rx_uplink++;
            s.last_uplink_ms = now_ms();
            status_unlock();

            /* Publish payload (after the 12-byte header). */
            const char *payload = (const char *)(buf + SEMTECH_DATA_HEADER_SIZE);
            int payload_len = n - SEMTECH_DATA_HEADER_SIZE;
            if (payload_len <= 0) continue;

            if (s.mqtt && s.broker_connected) {
                int mid = esp_mqtt_client_publish(s.mqtt, s.topic_up,
                                                  payload, payload_len,
                                                  s.cfg.qos_up, 0);
                status_lock();
                if (mid >= 0) s.cnt_tx_publish++;
                else          s.cnt_publish_err++;
                status_unlock();
            } else {
                status_lock();
                s.cnt_publish_err++;
                status_unlock();
            }
        } else {
            /* Other types on the up socket (TX_ACK arrives on sock_dn, not here). */
            ESP_LOGD(TAG, "udp_up: ignoring pkt id %u", pkt_id);
        }
    }
    heap_caps_free(buf);
    ESP_LOGI(TAG, "udp_up task exiting");
    s.task_up = NULL;
    vTaskDelete(NULL);
}

/* --------------------------------------------------------------------------
 * Bridge UDP downlink-socket worker
 *
 * Receives PULL_DATA from pkt_fwd, sends PULL_ACK, and most importantly
 * records the source sockaddr so the MQTT event handler can send PULL_RESP
 * back to it. Also receives TX_ACK (silently dropped in v1). */
static void udp_dn_task(void *arg)
{
    (void)arg;
    uint8_t *buf = heap_caps_malloc(UDP_RX_BUFSIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) { ESP_LOGE(TAG, "udp_dn: out of memory"); vTaskDelete(NULL); return; }

    while (!s.udp_stop) {
        struct sockaddr_in src = {0};
        socklen_t          sl  = sizeof(src);
        int n = recvfrom(s.sock_dn, buf, UDP_RX_BUFSIZE, 0,
                         (struct sockaddr *)&src, &sl);
        if (n < 0) {
            if (s.udp_stop) break;
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (n < 4) continue;

        uint8_t version = buf[0];
        uint8_t pkt_id  = buf[3];
        if (version != PROTOCOL_VERSION) continue;

        if (pkt_id == PKT_PULL_DATA) {
            /* PULL_ACK = [version, token_h, token_l, PKT_PULL_ACK] */
            uint8_t ack[4] = { PROTOCOL_VERSION, buf[1], buf[2], PKT_PULL_ACK };
            sendto(s.sock_dn, ack, sizeof(ack), 0, (struct sockaddr *)&src, sl);

            /* Remember where to send PULL_RESP. */
            portENTER_CRITICAL(&s.dn_lock);
            s.dn_src         = src;
            s.dn_src_valid   = true;
            s.dn_last_seen_ms = (uint32_t)now_ms();
            portEXIT_CRITICAL(&s.dn_lock);

        } else if (pkt_id == PKT_TX_ACK) {
            /* pkt_fwd reports the outcome of a previous PULL_RESP. Silent drop
             * in v1; payload is JSON {"txpk_ack":{"error":...}}. */
            ESP_LOGD(TAG, "udp_dn: TX_ACK received (dropped)");
        } else {
            ESP_LOGD(TAG, "udp_dn: ignoring pkt id %u", pkt_id);
        }
    }
    heap_caps_free(buf);
    ESP_LOGI(TAG, "udp_dn task exiting");
    s.task_dn = NULL;
    vTaskDelete(NULL);
}

/* --------------------------------------------------------------------------
 * MQTT event handler: forward downlink JSON -> PULL_RESP -> pkt_fwd
 * -------------------------------------------------------------------------- */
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
        /* Subscribe to downlink topic. */
        esp_mqtt_client_subscribe(s.mqtt, s.topic_dn, s.cfg.qos_dn);
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected");
        status_lock();
        s.broker_connected = false;
        if (s.last_disc_reason[0] == '\0') {
            strncpy(s.last_disc_reason, "disconnected", sizeof(s.last_disc_reason) - 1);
        }
        status_unlock();
        break;

    case MQTT_EVENT_DATA: {
        if (!ev->topic_len || !ev->data_len) break;
        /* Only act on full payloads (esp-mqtt fragments very large messages
         * into multiple DATA events; for our typical txpk size it arrives in
         * one chunk -- if it ever doesn't we just drop it for v1). */
        if (ev->current_data_offset != 0 ||
            ev->total_data_len != ev->data_len) {
            ESP_LOGW(TAG, "downlink fragment ignored (%d/%d)",
                     ev->data_len, ev->total_data_len);
            break;
        }
        /* Confirm the topic matches our downlink. esp-mqtt only delivers
         * topics we subscribed to, but be defensive. */
        if (ev->topic_len != (int)strlen(s.topic_dn) ||
            strncmp(ev->topic, s.topic_dn, ev->topic_len) != 0) {
            break;
        }

        status_lock();
        s.cnt_rx_subscribe++;
        s.last_downlink_ms = now_ms();
        status_unlock();

        /* Snapshot pkt_fwd's PULL_DATA source under the critical section. */
        struct sockaddr_in dst = {0};
        bool have_dst = false;
        portENTER_CRITICAL(&s.dn_lock);
        if (s.dn_src_valid) {
            dst = s.dn_src;
            have_dst = true;
        }
        portEXIT_CRITICAL(&s.dn_lock);

        if (!have_dst) {
            ESP_LOGW(TAG, "downlink received but no PULL_DATA seen yet; dropping");
            break;
        }

        uint16_t token = (uint16_t)esp_random();
        uint8_t *pkt = NULL;
        size_t pkt_len = 0;
        pull_resp_build_result_t build_result = build_pull_resp(
            ev->data, (size_t)ev->data_len, token, &pkt, &pkt_len);
        if (build_result != PULL_RESP_BUILD_OK) {
            if (build_result == PULL_RESP_BUILD_INVALID_JSON) {
                ESP_LOGW(TAG, "downlink: invalid txpk JSON");
            } else if (build_result == PULL_RESP_BUILD_TOO_LARGE) {
                ESP_LOGW(TAG, "downlink: payload too large");
            } else {
                ESP_LOGE(TAG, "downlink: out of memory");
            }
            status_lock(); s.cnt_publish_err++; status_unlock();
            break;
        }

        /* Must send from sock_dn (source port == local_port_dn) so pkt_fwd's
         * connect()ed sock_down will accept the reply. */
        int rc = sendto(s.sock_dn, pkt, pkt_len, 0,
                        (struct sockaddr *)&dst, sizeof(dst));
        free(pkt);
        if (rc < 0) {
            ESP_LOGW(TAG, "downlink sendto failed: errno=%d", errno);
            status_lock(); s.cnt_publish_err++; status_unlock();
        } else {
            status_lock(); s.cnt_tx_pullresp++; status_unlock();
        }
        break;
    }

    case MQTT_EVENT_ERROR:
        if (ev->error_handle) {
            status_lock();
            snprintf(s.last_disc_reason, sizeof(s.last_disc_reason),
                     "err type=%d tls=%d sock=%d",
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

/* --------------------------------------------------------------------------
 * UDP socket binding (returns ESP_OK on success; on partial failure releases
 * everything so caller doesn't have to clean up). */
static esp_err_t bind_udp_sockets(void)
{
    s.sock_up = socket(AF_INET, SOCK_DGRAM, 0);
    s.sock_dn = socket(AF_INET, SOCK_DGRAM, 0);
    if (s.sock_up < 0 || s.sock_dn < 0) {
        ESP_LOGE(TAG, "socket() failed: errno=%d", errno);
        if (s.sock_up >= 0) close(s.sock_up);
        if (s.sock_dn >= 0) close(s.sock_dn);
        s.sock_up = s.sock_dn = -1;
        return ESP_FAIL;
    }

    int one = 1;
    setsockopt(s.sock_up, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(s.sock_dn, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),  /* 127.0.0.1, refuses external traffic */
    };

    addr.sin_port = htons(s.cfg.local_port_up);
    if (bind(s.sock_up, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "bind 127.0.0.1:%d (up) failed: errno=%d", s.cfg.local_port_up, errno);
        goto fail;
    }
    addr.sin_port = htons(s.cfg.local_port_dn);
    if (bind(s.sock_dn, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "bind 127.0.0.1:%d (dn) failed: errno=%d", s.cfg.local_port_dn, errno);
        goto fail;
    }
    ESP_LOGI(TAG, "UDP server bound at 127.0.0.1:%d (up), 127.0.0.1:%d (dn)",
             s.cfg.local_port_up, s.cfg.local_port_dn);
    return ESP_OK;

fail:
    close(s.sock_up); close(s.sock_dn);
    s.sock_up = s.sock_dn = -1;
    return ESP_FAIL;
}

static void close_udp_sockets(void)
{
    /* Closing while a recvfrom() is blocked makes lwIP return -1 with EBADF on
     * that fd; the workers see s.udp_stop and exit. */
    if (s.sock_up >= 0) { close(s.sock_up); s.sock_up = -1; }
    if (s.sock_dn >= 0) { close(s.sock_dn); s.sock_dn = -1; }
}

/* --------------------------------------------------------------------------
 * esp-mqtt setup
 *
 * Builds the v5.x nested config struct from s.cfg, loads PEMs from SPIFFS if
 * TLS is requested, calls esp_mqtt_client_init() + _start(). */
static bool uri_uses_tls(const char *uri)
{
    return uri && (strncmp(uri, "mqtts://", 8) == 0 ||
                   strncmp(uri, "wss://",   6) == 0);
}

static esp_err_t start_mqtt(void)
{
    if (s.cfg.broker_uri[0] == '\0') {
        ESP_LOGE(TAG, "no broker_uri configured; bridge will not start MQTT");
        return ESP_FAIL;
    }

    /* Pick client_id: explicit value first, otherwise gateway_ID. */
    const char *client_id = s.cfg.client_id[0] ? s.cfg.client_id : s.gateway_id;

    esp_mqtt_client_config_t cfg = {0};
    cfg.broker.address.uri = s.cfg.broker_uri;
    cfg.credentials.client_id = client_id;
    cfg.credentials.username  = s.cfg.username[0] ? s.cfg.username : NULL;
    if (s.cfg.password[0]) cfg.credentials.authentication.password = s.cfg.password;
    cfg.session.keepalive          = s.cfg.keepalive;
    cfg.session.disable_clean_session = !s.cfg.clean_session;
    cfg.network.reconnect_timeout_ms = 5000;
    cfg.network.timeout_ms           = 10000;
    cfg.task.priority   = 5;
    cfg.task.stack_size = 6144;
    cfg.buffer.size     = 8192;
    cfg.buffer.out_size = 4096;
    cfg.outbox.limit = GD6_MQTT_OUTBOX_LIMIT_BYTES;

    if (uri_uses_tls(s.cfg.broker_uri)) {
        if (s.cfg.tls.use_bundle) {
            /* IDF certificate bundle covers most public PKIs. */
            cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
        } else {
            s.ca_pem = load_pem_file(MQTT_BRIDGE_CA_PATH);
            if (!s.ca_pem) {
                ESP_LOGE(TAG, "tls=true, use_bundle=false but %s not loadable",
                         MQTT_BRIDGE_CA_PATH);
                return ESP_FAIL;
            }
            cfg.broker.verification.certificate     = s.ca_pem;
            cfg.broker.verification.certificate_len = 0; /* PEM */
        }
        if (s.cfg.tls.client_auth) {
            s.client_cert_pem = load_pem_file(MQTT_BRIDGE_CLIENT_CRT_PATH);
            s.client_key_pem  = load_pem_file(MQTT_BRIDGE_CLIENT_KEY_PATH);
            if (!s.client_cert_pem || !s.client_key_pem) {
                ESP_LOGE(TAG, "client_auth=true but client cert/key not loadable");
                return ESP_FAIL;
            }
            cfg.credentials.authentication.certificate     = s.client_cert_pem;
            cfg.credentials.authentication.certificate_len = 0;
            cfg.credentials.authentication.key             = s.client_key_pem;
            cfg.credentials.authentication.key_len         = 0;
        }
    }

    s.mqtt = esp_mqtt_client_init(&cfg);
    if (!s.mqtt) {
        ESP_LOGE(TAG, "esp_mqtt_client_init failed");
        return ESP_FAIL;
    }
    esp_err_t e = esp_mqtt_client_register_event(s.mqtt, ESP_EVENT_ANY_ID,
                                                 mqtt_event_handler, NULL);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "register_event failed: %s", esp_err_to_name(e));
        esp_mqtt_client_destroy(s.mqtt); s.mqtt = NULL;
        return e;
    }
    e = esp_mqtt_client_start(s.mqtt);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_mqtt_client_start failed: %s", esp_err_to_name(e));
        esp_mqtt_client_destroy(s.mqtt); s.mqtt = NULL;
        return e;
    }
    s.mqtt_started = true;
    ESP_LOGI(TAG, "MQTT client started, broker=%s topic_up=%s topic_dn=%s",
             s.cfg.broker_uri, s.topic_up, s.topic_dn);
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

/* --------------------------------------------------------------------------
 * Public API
 * -------------------------------------------------------------------------- */
esp_err_t mqtt_bridge_start(void)
{
    if (s.running) {
        ESP_LOGW(TAG, "already running");
        return ESP_ERR_INVALID_STATE;
    }

    if (!s.status_mtx) {
        s.status_mtx = xSemaphoreCreateMutex();
        if (!s.status_mtx) return ESP_ERR_NO_MEM;
    }

    mqtt_bridge_config_t cfg = {0};
    mqtt_bridge_config_load(&cfg);
    s.cfg = cfg;

    /* Even when disabled, mark running so the hook can report "inactive"
     * deterministically; just skip MQTT/UDP startup. */
    s.running = true;

    if (!s.cfg.enabled) {
        ESP_LOGI(TAG, "config.enabled=false; bridge loaded but not started");
        return ESP_OK;
    }

    /* Resolve gateway_ID (used for topics and the default MQTT client ID). */
    if (load_gateway_id(s.gateway_id, sizeof(s.gateway_id), &s.gateway_mac) != ESP_OK) {
        ESP_LOGE(TAG, "cannot read gateway_ID; bridge cannot start");
        s.running = false;
        return ESP_FAIL;
    }
    /* topic username segment: fall back to "default" when unconfigured. */
    const char *topic_user = s.cfg.username[0] ? s.cfg.username : "default";
    snprintf(s.topic_up, sizeof(s.topic_up), TOPIC_UP_FMT, topic_user, s.gateway_id);
    snprintf(s.topic_dn, sizeof(s.topic_dn), TOPIC_DN_FMT, topic_user, s.gateway_id);

    /* Bind UDP sockets BEFORE any worker tasks or MQTT start. */
    if (bind_udp_sockets() != ESP_OK) {
        s.running = false;
        return ESP_FAIL;
    }
    s.udp_started = true;
    s.udp_stop = false;
    s.dn_src_valid = false;

    if (xTaskCreatePinnedToCore(udp_up_task, "mqtt_br_up", 6 * 1024, NULL, 5, &s.task_up, tskNO_AFFINITY) != pdPASS ||
        xTaskCreatePinnedToCore(udp_dn_task, "mqtt_br_dn", 4 * 1024, NULL, 5, &s.task_dn, tskNO_AFFINITY) != pdPASS) {
        ESP_LOGE(TAG, "task spawn failed");
        s.udp_stop = true;
        close_udp_sockets();
        s.running = false;
        return ESP_FAIL;
    }

    /* Start MQTT client (async; it reconnects forever). */
    if (start_mqtt() != ESP_OK) {
        ESP_LOGW(TAG, "MQTT start failed; UDP server is still up so pkt_fwd will see ACKs but uplinks will be counted as errors until config is fixed");
    }

    ESP_LOGI(TAG, "bridge started; gw_id=%s", s.gateway_id);
    return ESP_OK;
}

esp_err_t mqtt_bridge_stop(void)
{
    if (!s.running) return ESP_OK;

    /* Tear down MQTT first so the event handler doesn't fire on closed sockets. */
    stop_mqtt();

    if (s.udp_started) {
        s.udp_stop = true;
        close_udp_sockets();
        /* Tasks check s.udp_stop on the next loop turn after recvfrom returns
         * (which is immediate on socket close). Give them a brief moment. */
        for (int i = 0; i < 20 && (s.task_up || s.task_dn); i++) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        s.udp_started = false;
    }

    portENTER_CRITICAL(&s.dn_lock);
    s.dn_src_valid = false;
    portEXIT_CRITICAL(&s.dn_lock);

    s.running = false;
    ESP_LOGI(TAG, "bridge stopped");
    return ESP_OK;
}

esp_err_t mqtt_bridge_apply_config(void)
{
    mqtt_bridge_stop();
    return mqtt_bridge_start();
}

bool mqtt_bridge_is_active(void)
{
    return s.running && s.cfg.enabled;
}

esp_err_t mqtt_bridge_get_status(mqtt_bridge_status_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    out->enabled = s.cfg.enabled;
    strncpy(out->broker_uri, s.cfg.broker_uri, sizeof(out->broker_uri) - 1);
    if (!s.status_mtx) return ESP_OK;

    status_lock();
    out->broker_connected     = s.broker_connected;
    strncpy(out->last_disconnect_reason, s.last_disc_reason,
            sizeof(out->last_disconnect_reason) - 1);
    if (s.broker_connected && s.connected_at_us > 0) {
        out->uptime_s = (uint32_t)((esp_timer_get_time() - s.connected_at_us) / 1000000);
    }
    out->rx_uplink_count     = s.cnt_rx_uplink;
    out->tx_publish_count    = s.cnt_tx_publish;
    out->publish_error_count = s.cnt_publish_err;
    out->rx_subscribe_count  = s.cnt_rx_subscribe;
    out->tx_pullresp_count   = s.cnt_tx_pullresp;
    out->last_uplink_ms      = s.last_uplink_ms;
    out->last_downlink_ms    = s.last_downlink_ms;
    status_unlock();
    return ESP_OK;
}
