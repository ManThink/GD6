#include "net_route_mgr.h"

#include <string.h>
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/ip4_addr.h"

static const char *TAG = "route_mgr";

static struct {
    net_link_t   primary;
    esp_netif_t *eth;
    esp_netif_t *ppp;
    esp_netif_t *sta;
    bool         eth_link_up;
} s = { .primary = NET_LINK_ETH };

static StaticSemaphore_t s_route_mutex_storage;
static SemaphoreHandle_t s_route_mutex;
static portMUX_TYPE s_route_mutex_init_lock = portMUX_INITIALIZER_UNLOCKED;

static void ensure_route_mutex(void)
{
    portENTER_CRITICAL(&s_route_mutex_init_lock);
    if (s_route_mutex == NULL)
        s_route_mutex = xSemaphoreCreateMutexStatic(&s_route_mutex_storage);
    SemaphoreHandle_t mutex = s_route_mutex;
    portEXIT_CRITICAL(&s_route_mutex_init_lock);
    configASSERT(mutex != NULL);
}

static void route_lock(void)
{
    ensure_route_mutex();
    BaseType_t taken = xSemaphoreTake(s_route_mutex, portMAX_DELAY);
    configASSERT(taken == pdTRUE);
    (void)taken;
}

static void route_unlock(void)
{
    BaseType_t given = xSemaphoreGive(s_route_mutex);
    configASSERT(given == pdTRUE);
    (void)given;
}

static bool netif_has_ip(esp_netif_t *nif)
{
    if (!nif) return false;
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(nif, &ip) != ESP_OK) return false;
    return ip.ip.addr != 0;
}

/* 静态 IP 在 PHY 断开后仍可从 netif 读到，不能单凭有地址就当 ETH 可用。 */
static bool eth_usable(void)
{
    return s.eth_link_up && netif_has_ip(s.eth);
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    net_route_mgr_reevaluate();
}

static void reevaluate_locked(void)
{
    bool eth_up = eth_usable();
    bool sta_up = netif_has_ip(s.sta);
    bool ppp_up = netif_has_ip(s.ppp);

    esp_netif_t *want = NULL;
    const char  *name = "none";

    if (s.primary == NET_LINK_4G) {
        if      (ppp_up) { want = s.ppp; name = "PPP"; }
        else if (eth_up) { want = s.eth; name = "ETH"; }
        else if (sta_up) { want = s.sta; name = "WIFI"; }
    } else {
        if      (eth_up) { want = s.eth; name = "ETH"; }
        else if (sta_up) { want = s.sta; name = "WIFI"; }
        else if (ppp_up) { want = s.ppp; name = "PPP"; }
    }

    if (want) {
        if (esp_netif_set_default_netif(want) == ESP_OK) {
            ESP_LOGI(TAG, "default route -> %s", name);
        }
    } else {
        ESP_LOGW(TAG, "no link has IP; default route unchanged");
    }
}

esp_err_t net_route_mgr_init(void)
{
    ensure_route_mutex();
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP,  on_ip_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_ip_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,  on_ip_event, NULL);
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_ip_event, NULL);
    return ESP_OK;
}

void net_route_mgr_set_netifs(esp_netif_t *eth, esp_netif_t *ppp)
{
    route_lock();
    s.eth = eth;
    s.ppp = ppp;
    if (!eth) s.eth_link_up = false;
    reevaluate_locked();
    route_unlock();
}

void net_route_mgr_set_eth_netif(esp_netif_t *eth)
{
    route_lock();
    s.eth = eth;
    if (!eth) s.eth_link_up = false;
    reevaluate_locked();
    route_unlock();
}

void net_route_mgr_set_eth_link_up(bool up)
{
    route_lock();
    s.eth_link_up = up;
    reevaluate_locked();
    route_unlock();
}

void net_route_mgr_set_ppp_netif(esp_netif_t *ppp)
{
    route_lock();
    s.ppp = ppp;
    reevaluate_locked();
    route_unlock();
}

void net_route_mgr_set_sta_netif(esp_netif_t *sta)
{
    route_lock();
    s.sta = sta;
    reevaluate_locked();
    route_unlock();
}

void net_route_mgr_set_priority(net_link_t primary)
{
    route_lock();
    s.primary = primary;
    reevaluate_locked();
    route_unlock();
}

void net_route_mgr_reevaluate(void)
{
    route_lock();
    reevaluate_locked();
    route_unlock();
}

bool net_route_mgr_has_uplink(void)
{
    route_lock();
    bool has_uplink =
        eth_usable() || netif_has_ip(s.sta) || netif_has_ip(s.ppp);
    route_unlock();
    return has_uplink;
}
