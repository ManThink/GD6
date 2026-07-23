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

/** Update only the PPP netif handle. Pass NULL to clear (e.g. after teardown). Triggers reevaluate. */
void net_route_mgr_set_ppp_netif(esp_netif_t *ppp);

/** Update only the WiFi STA netif handle. Pass NULL to clear. Triggers reevaluate. */
void net_route_mgr_set_sta_netif(esp_netif_t *sta);

/** 当前是否有任一上行链路（ETH 或 PPP）拿到有效 IP。返回一个瞬时快照。
 *  与本模块其它函数一样，netif 句柄的读写无显式锁；建议在启动序列或事件
 *  循环任务中调用，此时写路径已稳定。 */
bool net_route_mgr_has_uplink(void);

#ifdef __cplusplus
}
#endif
