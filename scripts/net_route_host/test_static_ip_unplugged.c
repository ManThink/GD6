#include <stdio.h>
#include "esp_netif.h"
#include "net_route_mgr.h"

static int g_fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

/* 用户现场：有线配静态 IP、网线未插，4G 已拿到 PPP 地址。
 * 默认路由必须走 PPP，不能因为 netif 上仍挂着静态地址就选 ETH。 */
static void test_static_ip_unplugged_falls_to_ppp(void)
{
    esp_netif_t eth = { .ip_addr = 0x3201A8C0u }; /* 192.168.1.50 */
    esp_netif_t ppp = { .ip_addr = 0x59482F0Au }; /* 10.47.68.89 */

    stub_reset_default_netif();
    expect(net_route_mgr_init() == ESP_OK, "init");
    net_route_mgr_set_priority(NET_LINK_ETH);
    net_route_mgr_set_eth_link_up(false);
    net_route_mgr_set_netifs(&eth, &ppp);

    expect(stub_default_netif() == &ppp, "unplugged static ETH must not beat PPP");
    expect(net_route_mgr_has_uplink(), "PPP IP is a real uplink");
}

static void test_link_up_static_ip_prefers_eth(void)
{
    esp_netif_t eth = { .ip_addr = 0x3201A8C0u };
    esp_netif_t ppp = { .ip_addr = 0x59482F0Au };

    stub_reset_default_netif();
    net_route_mgr_set_priority(NET_LINK_ETH);
    net_route_mgr_set_netifs(&eth, &ppp);
    net_route_mgr_set_eth_link_up(true);

    expect(stub_default_netif() == &eth, "linked static ETH remains primary");
}

static void test_unplug_after_link_falls_back_to_ppp(void)
{
    esp_netif_t eth = { .ip_addr = 0x3201A8C0u };
    esp_netif_t ppp = { .ip_addr = 0x59482F0Au };

    net_route_mgr_set_priority(NET_LINK_ETH);
    net_route_mgr_set_netifs(&eth, &ppp);
    net_route_mgr_set_eth_link_up(true);
    net_route_mgr_set_eth_link_up(false);

    expect(stub_default_netif() == &ppp, "unplug must release ETH default route");
}

static void test_static_ip_alone_is_not_uplink(void)
{
    esp_netif_t eth = { .ip_addr = 0x3201A8C0u };

    net_route_mgr_set_eth_link_up(false);
    net_route_mgr_set_netifs(&eth, 0);
    expect(!net_route_mgr_has_uplink(), "static IP without PHY is not an uplink");
}

int main(void)
{
    test_static_ip_unplugged_falls_to_ppp();
    test_link_up_static_ip_prefers_eth();
    test_unplug_after_link_falls_back_to_ppp();
    test_static_ip_alone_is_not_uplink();
    if (g_fails) {
        fprintf(stderr, "%d failed\n", g_fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
