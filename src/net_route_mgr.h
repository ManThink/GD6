#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NET_LINK_ETH  = 0,
    NET_LINK_4G   = 1,
    NET_LINK_WIFI = 2,
} net_link_t;

/** Initialize. Registers got_ip / lost_ip handlers for both eth and ppp. */
esp_err_t net_route_mgr_init(void);

/** Update primary link preference (called when web config changes). */
void net_route_mgr_set_priority(net_link_t primary);

/** Re-pick the default netif based on current link state + priority.
 *  Called from got_ip / lost_ip callbacks. Idempotent. */
void net_route_mgr_reevaluate(void);

/** Pass in the netif handles owned by each driver; either may be NULL until ready. */
void net_route_mgr_set_netifs(esp_netif_t *eth, esp_netif_t *ppp);

/** Update only the ETH netif handle. Pass NULL to clear. Triggers reevaluate. */
void net_route_mgr_set_eth_netif(esp_netif_t *eth);

/** 有线 PHY 是否已连接。静态 IP 在网线断开后仍会留在 netif 上，
 *  必须与 IP 分开跟踪，否则默认路由会一直占着 ETH。 */
void net_route_mgr_set_eth_link_up(bool up);

/** Update only the PPP netif handle. Pass NULL to clear (e.g. after teardown). Triggers reevaluate. */
void net_route_mgr_set_ppp_netif(esp_netif_t *ppp);

/** Update only the WiFi STA netif handle. Pass NULL to clear. Triggers reevaluate. */
void net_route_mgr_set_sta_netif(esp_netif_t *sta);

/** 当前是否有任一可用上行（ETH 需 PHY 连接且有 IP；STA/PPP 有 IP 即可）。 */
bool net_route_mgr_has_uplink(void);

#ifdef __cplusplus
}
#endif
