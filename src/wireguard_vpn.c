#include "wireguard_vpn.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "lwip/ip4_addr.h"
#include "lwip/netdb.h"
#include "lwip/netif.h"

#include "esp_wireguard.h"
#include "ethernet_w5500.h"
#include "net_route_mgr.h"

static const char *TAG = "wg_vpn";

#define WG_SUPERVISOR_STACK     6144
#define WG_SUPERVISOR_PRIO      4
#define WG_MIN_VALID_EPOCH      1700000000LL /* 2023-11-14 UTC */
#define WG_DDNS_REFRESH_DOWN_S  60
#define WG_READY_BIT            BIT0

static struct {
    bool                    inited;
    SemaphoreHandle_t       op_mtx;
    SemaphoreHandle_t       status_mtx;
    SemaphoreHandle_t       worker_done;
    EventGroupHandle_t      ready_grp;

    TaskHandle_t            worker_task;
    volatile bool           worker_stop;
    volatile bool           uplink_dirty;

    wireguard_config_t      cfg;
    wireguard_status_t      status;
    int64_t                 connected_at_us;
} s;

static void status_lock(void)
{
    if (s.status_mtx) xSemaphoreTake(s.status_mtx, portMAX_DELAY);
}

static void status_unlock(void)
{
    if (s.status_mtx) xSemaphoreGive(s.status_mtx);
}

static bool time_is_synced(void)
{
    return (int64_t)time(NULL) >= WG_MIN_VALID_EPOCH;
}

const char *wireguard_vpn_state_str(wg_vpn_state_t st)
{
    switch (st) {
        case WG_VPN_STATE_DISABLED:       return "disabled";
        case WG_VPN_STATE_WAITING_UPLINK: return "waiting_uplink";
        case WG_VPN_STATE_WAITING_TIME:   return "waiting_time";
        case WG_VPN_STATE_RESOLVING:      return "resolving";
        case WG_VPN_STATE_CONNECTING:     return "connecting";
        case WG_VPN_STATE_CONNECTED:      return "connected";
        case WG_VPN_STATE_ERROR:          return "error";
        default:                          return "unknown";
    }
}

static void reset_status_from_cfg_locked(const wireguard_config_t *cfg)
{
    memset(&s.status, 0, sizeof(s.status));
    s.status.enabled = cfg->enabled;
    s.status.state = cfg->enabled ? WG_VPN_STATE_WAITING_UPLINK : WG_VPN_STATE_DISABLED;
    s.status.time_synced = time_is_synced();
    s.status.last_handshake_age_s = -1;

    strncpy(s.status.interface_ip, cfg->address, sizeof(s.status.interface_ip) - 1);
    if (cfg->private_key[0] != '\0') {
        (void)esp_wireguard_derive_public_key(cfg->private_key, s.status.public_key);
    }
    if (cfg->peer.endpoint[0] != '\0') {
        snprintf(s.status.endpoint, sizeof(s.status.endpoint),
                 "%s:%u", cfg->peer.endpoint, (unsigned)cfg->peer.port);
    }
    strncpy(s.status.uplink, net_route_mgr_active_link_name(), sizeof(s.status.uplink) - 1);
    strncpy(s.status.routing_mode,
            wireguard_config_is_full_tunnel(cfg) ? "full" : "split",
            sizeof(s.status.routing_mode) - 1);
    s.connected_at_us = 0;
}

static void set_state_and_error(wg_vpn_state_t st, const char *err)
{
    status_lock();
    s.status.state = st;
    s.status.time_synced = time_is_synced();
    strncpy(s.status.uplink, net_route_mgr_active_link_name(), sizeof(s.status.uplink) - 1);
    s.status.uplink[sizeof(s.status.uplink) - 1] = '\0';
    if (st != WG_VPN_STATE_CONNECTED) {
        s.status.peer_up = false;
        s.status.uptime_s = 0;
        s.connected_at_us = 0;
    }
    if (err) {
        strncpy(s.status.last_error, err, sizeof(s.status.last_error) - 1);
        s.status.last_error[sizeof(s.status.last_error) - 1] = '\0';
    } else {
        s.status.last_error[0] = '\0';
    }
    status_unlock();
}

static bool resolve_endpoint_ipv4(const char *host, ip4_addr_t *out_ip)
{
    if (!host || !host[0] || !out_ip) return false;
    if (ip4addr_aton(host, out_ip)) {
        return !ip4_addr_isany_val(*out_ip);
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    struct addrinfo *res = NULL;
    int rc = lwip_getaddrinfo(host, NULL, &hints, &res);
    if (rc != 0 || !res) {
        return false;
    }

    bool found = false;
    for (struct addrinfo *p = res; p != NULL; p = p->ai_next) {
        if (p->ai_family == AF_INET && p->ai_addr) {
            struct sockaddr_in *sin = (struct sockaddr_in *)p->ai_addr;
            out_ip->addr = sin->sin_addr.s_addr;
            if (!ip4_addr_isany_val(*out_ip)) {
                found = true;
                break;
            }
        }
    }
    lwip_freeaddrinfo(res);
    return found;
}

static bool endpoint_is_literal_ip(const char *host)
{
    ip4_addr_t tmp;
    return host && ip4addr_aton(host, &tmp) != 0;
}

static uint32_t get_esp_netif_ip(esp_netif_t *nif)
{
    if (!nif) return 0;
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(nif, &info) != ESP_OK) return 0;
    return info.ip.addr;
}

static void on_route_changed(esp_netif_t *active_netif, void *arg)
{
    (void)active_netif;
    (void)arg;
    s.uplink_dirty = true;
    TaskHandle_t task = s.worker_task;
    if (task) {
        xTaskNotifyGive(task);
    }
}

static bool build_wg_driver_config(const wireguard_config_t *cfg,
                                   const ip4_addr_t *endpoint_ip,
                                   struct netif *phys_netif,
                                   esp_wireguard_config_t *out)
{
    memset(out, 0, sizeof(*out));
    uint32_t local_ip_be = 0;
    uint8_t local_prefix = 32;
    if (!wireguard_config_parse_cidr(cfg->address, &local_ip_be, &local_prefix,
                                     false, false, NULL, 0)) {
        return false;
    }

    out->private_key = cfg->private_key;
    out->peer_public_key = cfg->peer.public_key;
    out->preshared_key = cfg->peer.preshared_key[0] ? cfg->peer.preshared_key : NULL;
    out->local_ip.addr = local_ip_be;
    out->listen_port = cfg->listen_port;
    out->mtu = cfg->mtu;
    ip4_addr_copy(out->endpoint_ip, *endpoint_ip);
    out->endpoint_port = cfg->peer.port;
    out->persistent_keepalive = cfg->peer.persistent_keepalive;
    out->underlying_netif = phys_netif;

    out->allowed_ip_count = 0;
    for (size_t i = 0; i < cfg->peer.allowed_ip_count && i < ESP_WIREGUARD_MAX_ALLOWED_IPS; i++) {
        uint32_t net_be = 0;
        uint8_t pref = 32;
        if (wireguard_config_parse_cidr(cfg->peer.allowed_ips[i], &net_be, &pref,
                                        true, true, NULL, 0)) {
            out->allowed_ips[out->allowed_ip_count].ip.addr = net_be;
            out->allowed_ips[out->allowed_ip_count].prefix = pref;
            out->allowed_ip_count++;
        }
    }
    return out->allowed_ip_count > 0;
}

static void supervisor_sleep_ms(uint32_t ms)
{
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms));
}

static void wg_supervisor_task(void *arg)
{
    (void)arg;
    wireguard_config_t cfg = s.cfg;
    esp_wireguard_handle_t handle = NULL;
    esp_netif_t *bound_esp_netif = NULL;
    uint32_t bound_ip = 0;
    ip4_addr_t resolved_ep;
    ip4_addr_set_zero(&resolved_ep);
    bool ep_is_hostname = !endpoint_is_literal_ip(cfg.peer.endpoint);
    int resolve_backoff_s = 3;
    int disconnected_s = 0;
    bool was_connected = false;

    ESP_LOGI(TAG, "supervisor started (endpoint=%s:%u, mode=%s)",
             cfg.peer.endpoint, (unsigned)cfg.peer.port,
             wireguard_config_is_full_tunnel(&cfg) ? "full" : "split");

    while (!s.worker_stop) {
        /* 1. Wait for an active physical uplink */
        esp_netif_t *phys_esp = net_route_mgr_get_default_netif();
        uint32_t phys_ip = get_esp_netif_ip(phys_esp);
        struct netif *phys_lwip = phys_esp ? (struct netif *)esp_netif_get_netif_impl(phys_esp) : NULL;

        if (!net_route_mgr_has_uplink() || !phys_esp || !phys_lwip || phys_ip == 0) {
            if (handle && bound_esp_netif != NULL) {
                (void)esp_wireguard_update_uplink(handle, NULL, NULL);
                bound_esp_netif = NULL;
                bound_ip = 0;
            }
            if (was_connected) {
                was_connected = false;
                xEventGroupClearBits(s.ready_grp, WG_READY_BIT);
            }
            set_state_and_error(WG_VPN_STATE_WAITING_UPLINK, "waiting for physical uplink");
            supervisor_sleep_ms(1000);
            continue;
        }

        /* 2. Wait for wall-clock time sync (TAI64N handshake requirement) */
        if (!time_is_synced()) {
            ethernet_w5500_sntp_kick();
            set_state_and_error(WG_VPN_STATE_WAITING_TIME, "waiting for NTP time sync");
            supervisor_sleep_ms(1000);
            continue;
        }

        /* 3. Resolve peer endpoint & initialize tunnel if not yet created */
        if (!handle) {
            set_state_and_error(WG_VPN_STATE_RESOLVING, "");
            if (!resolve_endpoint_ipv4(cfg.peer.endpoint, &resolved_ep)) {
                ESP_LOGW(TAG, "DNS resolve failed for %s; retrying in %d s",
                         cfg.peer.endpoint, resolve_backoff_s);
                set_state_and_error(WG_VPN_STATE_ERROR, "endpoint DNS resolution failed");
                s.uplink_dirty = false;
                for (int waited = 0; waited < resolve_backoff_s && !s.worker_stop && !s.uplink_dirty; waited++) {
                    supervisor_sleep_ms(1000);
                }
                if (s.uplink_dirty) {
                    resolve_backoff_s = 3;
                } else if (resolve_backoff_s < 30) {
                    resolve_backoff_s *= 2;
                    if (resolve_backoff_s > 30) resolve_backoff_s = 30;
                }
                continue;
            }
            resolve_backoff_s = 3;

            esp_wireguard_config_t wg_cfg;
            if (!build_wg_driver_config(&cfg, &resolved_ep, phys_lwip, &wg_cfg)) {
                set_state_and_error(WG_VPN_STATE_ERROR, "invalid wireguard config");
                supervisor_sleep_ms(5000);
                continue;
            }

            esp_err_t err = esp_wireguard_init(&wg_cfg, &handle);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "esp_wireguard_init failed: %s", esp_err_to_name(err));
                set_state_and_error(WG_VPN_STATE_ERROR, "wireguard init failed");
                supervisor_sleep_ms(5000);
                continue;
            }

            bound_esp_netif = phys_esp;
            bound_ip = phys_ip;
            s.uplink_dirty = false;
            disconnected_s = 0;

            status_lock();
            snprintf(s.status.endpoint_ip, sizeof(s.status.endpoint_ip),
                     IPSTR, IP2STR(&resolved_ep));
            status_unlock();

            (void)esp_wireguard_connect(handle);
            set_state_and_error(WG_VPN_STATE_CONNECTING, "");
            ESP_LOGI(TAG, "connecting to %s (" IPSTR ":%u) via %s",
                     cfg.peer.endpoint, IP2STR(&resolved_ep),
                     (unsigned)cfg.peer.port, net_route_mgr_active_link_name());
        }

        /* 4. Handle physical uplink switch / IP change (seamless roaming) */
        if (s.uplink_dirty || phys_esp != bound_esp_netif || phys_ip != bound_ip) {
            s.uplink_dirty = false;
            ip4_addr_t new_ep = resolved_ep;
            if (ep_is_hostname && resolve_endpoint_ipv4(cfg.peer.endpoint, &new_ep)) {
                ip4_addr_copy(resolved_ep, new_ep);
            }
            bound_esp_netif = phys_esp;
            bound_ip = phys_ip;
            ESP_LOGI(TAG, "uplink changed -> %s, roaming WireGuard to " IPSTR ":%u",
                     net_route_mgr_active_link_name(), IP2STR(&resolved_ep),
                     (unsigned)cfg.peer.port);
            (void)esp_wireguard_update_uplink(handle, phys_lwip, &resolved_ep);
            disconnected_s = 0;
        }

        /* 5. Sample runtime stats & handle DDNS re-resolution when stuck disconnected */
        esp_wireguard_stats_t st;
        if (esp_wireguard_get_stats(handle, &st) == ESP_OK) {
            status_lock();
            s.status.time_synced = time_is_synced();
            s.status.peer_up = st.peer_up;
            s.status.last_handshake_epoch = st.last_handshake_epoch;
            s.status.last_handshake_age_s = st.last_handshake_age_s;
            s.status.handshake_count = st.handshake_count;
            s.status.tx_bytes = st.tx_bytes;
            s.status.rx_bytes = st.rx_bytes;
            s.status.tx_packets = st.tx_packets;
            s.status.rx_packets = st.rx_packets;
            if (!ip4_addr_isany_val(st.endpoint_ip)) {
                snprintf(s.status.endpoint_ip, sizeof(s.status.endpoint_ip),
                         IPSTR, IP2STR(&st.endpoint_ip));
            }
            strncpy(s.status.uplink, net_route_mgr_active_link_name(),
                    sizeof(s.status.uplink) - 1);
            s.status.uplink[sizeof(s.status.uplink) - 1] = '\0';

            if (st.peer_up) {
                if (!was_connected) {
                    s.connected_at_us = esp_timer_get_time();
                    was_connected = true;
                    xEventGroupSetBits(s.ready_grp, WG_READY_BIT);
                }
                s.status.state = WG_VPN_STATE_CONNECTED;
                s.status.uptime_s = (uint32_t)((esp_timer_get_time() - s.connected_at_us) / 1000000LL);
                s.status.last_error[0] = '\0';
                disconnected_s = 0;
            } else {
                if (was_connected) {
                    was_connected = false;
                    s.connected_at_us = 0;
                    xEventGroupClearBits(s.ready_grp, WG_READY_BIT);
                }
                s.status.state = WG_VPN_STATE_CONNECTING;
                s.status.uptime_s = 0;
                disconnected_s++;
                if (disconnected_s >= 15) {
                    snprintf(s.status.last_error, sizeof(s.status.last_error),
                             "handshake timeout");
                }
            }
            status_unlock();

            if (!st.peer_up && ep_is_hostname && disconnected_s >= WG_DDNS_REFRESH_DOWN_S) {
                disconnected_s = 0;
                ip4_addr_t refreshed;
                if (resolve_endpoint_ipv4(cfg.peer.endpoint, &refreshed) &&
                    refreshed.addr != resolved_ep.addr) {
                    ESP_LOGI(TAG, "DDNS updated %s -> " IPSTR,
                             cfg.peer.endpoint, IP2STR(&refreshed));
                    ip4_addr_copy(resolved_ep, refreshed);
                    (void)esp_wireguard_update_uplink(handle, phys_lwip, &resolved_ep);
                }
            }
        }

        supervisor_sleep_ms(1000);
    }

    if (handle) {
        (void)esp_wireguard_disconnect(handle);
        (void)esp_wireguard_deinit(handle);
        handle = NULL;
    }

    xEventGroupClearBits(s.ready_grp, WG_READY_BIT);
    ESP_LOGI(TAG, "supervisor exiting");
    if (s.worker_done) {
        xSemaphoreGive(s.worker_done);
    }
    /* Suspend so caller synchronously reclaims stack via vTaskDelete (same pattern as remote_config.c). */
    for (;;) {
        vTaskSuspend(NULL);
    }
}

static void stop_worker_locked(void)
{
    if (!s.worker_task) return;
    s.worker_stop = true;
    xTaskNotifyGive(s.worker_task);
    if (s.worker_done) {
        if (xSemaphoreTake(s.worker_done, pdMS_TO_TICKS(10000)) != pdTRUE) {
            ESP_LOGW(TAG, "supervisor stop wait timed out");
        }
    }
    vTaskDelete(s.worker_task);
    s.worker_task = NULL;
    s.worker_stop = false;
    xEventGroupClearBits(s.ready_grp, WG_READY_BIT);
}

static esp_err_t start_from_loaded_cfg_locked(void)
{
    status_lock();
    reset_status_from_cfg_locked(&s.cfg);
    status_unlock();

    if (!s.cfg.enabled) {
        ESP_LOGI(TAG, "WireGuard disabled by configuration");
        return ESP_OK;
    }

    char err_msg[96];
    if (!wireguard_config_validate(&s.cfg, err_msg, sizeof(err_msg))) {
        ESP_LOGW(TAG, "WireGuard enabled but config invalid: %s", err_msg);
        set_state_and_error(WG_VPN_STATE_ERROR, err_msg);
        return ESP_OK;
    }

    s.worker_stop = false;
    s.uplink_dirty = false;
    if (s.worker_done) {
        xSemaphoreTake(s.worker_done, 0); /* drain any stale signal */
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        wg_supervisor_task, "wg_vpn", WG_SUPERVISOR_STACK,
        NULL, WG_SUPERVISOR_PRIO, &s.worker_task, tskNO_AFFINITY);
    if (ok != pdPASS) {
        s.worker_task = NULL;
        ESP_LOGE(TAG, "failed to create WireGuard supervisor task");
        set_state_and_error(WG_VPN_STATE_ERROR, "out of memory starting supervisor");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t wireguard_vpn_init(void)
{
    if (s.inited) return ESP_OK;

    s.op_mtx = xSemaphoreCreateMutex();
    s.status_mtx = xSemaphoreCreateMutex();
    s.worker_done = xSemaphoreCreateBinary();
    s.ready_grp = xEventGroupCreate();
    if (!s.op_mtx || !s.status_mtx || !s.worker_done || !s.ready_grp) {
        ESP_LOGE(TAG, "failed to allocate sync primitives");
        return ESP_ERR_NO_MEM;
    }

    s.inited = true;
    net_route_mgr_set_change_cb(on_route_changed, NULL);

    xSemaphoreTake(s.op_mtx, portMAX_DELAY);
    (void)wireguard_config_load(&s.cfg);
    esp_err_t err = start_from_loaded_cfg_locked();
    xSemaphoreGive(s.op_mtx);
    return err;
}

esp_err_t wireguard_vpn_apply_config(void)
{
    if (!s.inited) {
        return wireguard_vpn_init();
    }
    xSemaphoreTake(s.op_mtx, portMAX_DELAY);
    stop_worker_locked();
    (void)wireguard_config_load(&s.cfg);
    esp_err_t err = start_from_loaded_cfg_locked();
    xSemaphoreGive(s.op_mtx);
    return err;
}

esp_err_t wireguard_vpn_stop(void)
{
    if (!s.inited) return ESP_OK;
    xSemaphoreTake(s.op_mtx, portMAX_DELAY);
    stop_worker_locked();
    status_lock();
    s.status.state = WG_VPN_STATE_DISABLED;
    s.status.peer_up = false;
    s.status.uptime_s = 0;
    s.status.last_error[0] = '\0';
    status_unlock();
    xSemaphoreGive(s.op_mtx);
    return ESP_OK;
}

bool wireguard_vpn_is_enabled(void)
{
    if (!s.inited) return false;
    status_lock();
    bool en = s.status.enabled;
    status_unlock();
    return en;
}

bool wireguard_vpn_is_connected(void)
{
    if (!s.inited) return false;
    status_lock();
    bool up = s.status.peer_up;
    status_unlock();
    return up;
}

bool wireguard_vpn_wait_ready(uint32_t timeout_ms)
{
    if (!s.inited || !wireguard_vpn_is_enabled()) return true;
    if (wireguard_vpn_is_connected()) return true;
    if (!s.ready_grp || timeout_ms == 0) return false;

    EventBits_t bits = xEventGroupWaitBits(
        s.ready_grp, WG_READY_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(timeout_ms));
    return (bits & WG_READY_BIT) != 0;
}

void wireguard_vpn_get_status(wireguard_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->last_handshake_age_s = -1;
    strncpy(out->uplink, "none", sizeof(out->uplink) - 1);
    strncpy(out->routing_mode, "split", sizeof(out->routing_mode) - 1);
    if (!s.inited) return;

    status_lock();
    *out = s.status;
    out->time_synced = time_is_synced();
    strncpy(out->uplink, net_route_mgr_active_link_name(), sizeof(out->uplink) - 1);
    out->uplink[sizeof(out->uplink) - 1] = '\0';
    status_unlock();
}
