#include "net_route_mgr.h"

#include <string.h>
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/ip4_addr.h"

static const char *TAG = "route_mgr";

static struct {
    net_link_t   primary;
    esp_netif_t *eth;
    esp_netif_t *ppp;
    esp_netif_t *sta;
} s = { .primary = NET_LINK_ETH };

static bool netif_has_ip(esp_netif_t *nif)
{
    if (!nif) return false;
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(nif, &ip) != ESP_OK) return false;
    return ip.ip.addr != 0;
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    net_route_mgr_reevaluate();
}

esp_err_t net_route_mgr_init(void)
{
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP,  on_ip_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_ip_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,  on_ip_event, NULL);
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_ip_event, NULL);
    return ESP_OK;
}

void net_route_mgr_set_netifs(esp_netif_t *eth, esp_netif_t *ppp)
{
    s.eth = eth;
    s.ppp = ppp;
    net_route_mgr_reevaluate();
}

void net_route_mgr_set_eth_netif(esp_netif_t *eth)
{
    s.eth = eth;
    net_route_mgr_reevaluate();
}

void net_route_mgr_set_ppp_netif(esp_netif_t *ppp)
{
    s.ppp = ppp;
    net_route_mgr_reevaluate();
}

void net_route_mgr_set_sta_netif(esp_netif_t *sta)
{
    s.sta = sta;
    net_route_mgr_reevaluate();
}

void net_route_mgr_set_priority(net_link_t primary)
{
    s.primary = primary;
    net_route_mgr_reevaluate();
}

void net_route_mgr_reevaluate(void)
{
    bool eth_up = netif_has_ip(s.eth);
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

bool net_route_mgr_has_uplink(void)
{
    return netif_has_ip(s.eth) || netif_has_ip(s.sta) || netif_has_ip(s.ppp);
}
