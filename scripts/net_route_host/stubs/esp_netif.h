#pragma once

#include <stdint.h>
#include "esp_err.h"

typedef struct stub_netif {
    uint32_t ip_addr;
} esp_netif_t;

typedef struct {
    struct {
        uint32_t addr;
    } ip, netmask, gw;
} esp_netif_ip_info_t;

esp_err_t esp_netif_get_ip_info(esp_netif_t *netif, esp_netif_ip_info_t *ip_info);
esp_err_t esp_netif_set_default_netif(esp_netif_t *netif);

esp_netif_t *stub_default_netif(void);
void stub_reset_default_netif(void);
