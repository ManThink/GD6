#include "esp_netif.h"
#include "esp_event.h"

const char *IP_EVENT = "IP_EVENT";
const char *WIFI_EVENT = "WIFI_EVENT";

static esp_netif_t *s_default;

esp_err_t esp_netif_get_ip_info(esp_netif_t *netif, esp_netif_ip_info_t *ip_info)
{
    if (!netif || !ip_info) return ESP_FAIL;
    ip_info->ip.addr = netif->ip_addr;
    ip_info->netmask.addr = 0;
    ip_info->gw.addr = 0;
    return ESP_OK;
}

esp_err_t esp_netif_set_default_netif(esp_netif_t *netif)
{
    s_default = netif;
    return ESP_OK;
}

esp_netif_t *stub_default_netif(void)
{
    return s_default;
}

void stub_reset_default_netif(void)
{
    s_default = 0;
}

esp_err_t esp_event_handler_register(esp_event_base_t event_base,
                                     int32_t event_id,
                                     esp_event_handler_t event_handler,
                                     void *event_handler_arg)
{
    (void)event_base;
    (void)event_id;
    (void)event_handler;
    (void)event_handler_arg;
    return ESP_OK;
}
