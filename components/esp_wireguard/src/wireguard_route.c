#include "wireguard_route.h"

#include <string.h>

#ifndef WIREGUARD_HOST_TEST
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#endif

static inline uint32_t be32_to_host(uint32_t be)
{
    const uint8_t *b = (const uint8_t *)&be;
    return ((uint32_t)b[0] << 24) |
           ((uint32_t)b[1] << 16) |
           ((uint32_t)b[2] << 8) |
           ((uint32_t)b[3]);
}

static inline uint32_t host_to_be32(uint32_t h)
{
    uint32_t out;
    uint8_t *b = (uint8_t *)&out;
    b[0] = (uint8_t)((h >> 24) & 0xffu);
    b[1] = (uint8_t)((h >> 16) & 0xffu);
    b[2] = (uint8_t)((h >> 8) & 0xffu);
    b[3] = (uint8_t)(h & 0xffu);
    return out;
}

uint32_t wg_prefix_to_mask_be(uint8_t prefix)
{
    if (prefix == 0) return 0u;
    if (prefix >= 32) return 0xffffffffu;
    uint32_t mask_host = 0xffffffffu << (32u - prefix);
    return host_to_be32(mask_host);
}

void wg_route_table_reset(wg_route_table_t *tbl)
{
    if (!tbl) return;
    memset(tbl, 0, sizeof(*tbl));
}

bool wg_route_table_add_cidr(wg_route_table_t *tbl, uint32_t ip_be, uint8_t prefix)
{
    if (!tbl || prefix > 32u || tbl->cidr_count >= WG_ROUTE_MAX_CIDRS) return false;
    uint32_t mask_be = wg_prefix_to_mask_be(prefix);
    uint32_t net_be = ip_be & mask_be;

    for (size_t i = 0; i < tbl->cidr_count; i++) {
        if (tbl->cidrs[i].prefix == prefix && tbl->cidrs[i].network_be == net_be) {
            return true; /* already present */
        }
    }

    wg_cidr_entry_t *e = &tbl->cidrs[tbl->cidr_count++];
    e->network_be = net_be;
    e->mask_be = mask_be;
    e->prefix = prefix;
    return true;
}

bool wg_route_table_allows_ip(const wg_route_table_t *tbl, uint32_t ip_be)
{
    if (!tbl || tbl->cidr_count == 0) return false;
    for (size_t i = 0; i < tbl->cidr_count; i++) {
        if ((ip_be & tbl->cidrs[i].mask_be) == tbl->cidrs[i].network_be) {
            return true;
        }
    }
    return false;
}

static bool dest_is_exempt(const wg_route_table_t *tbl, uint32_t dest_be)
{
    if (dest_be == 0u) return true;
    if (tbl->endpoint_ip_be != 0u && dest_be == tbl->endpoint_ip_be) {
        return true;
    }
    uint32_t h = be32_to_host(dest_be);
    if ((h >> 24) == 127u) return true;          /* 127.0.0.0/8 loopback */
    if ((h >> 16) == 0xa9feu) return true;       /* 169.254.0.0/16 link-local */
    if ((h >> 28) == 0xeu) return true;          /* 224.0.0.0/4 multicast */
    if (h == 0xffffffffu) return true;           /* 255.255.255.255 broadcast */
    return false;
}

bool wg_route_table_matches_dest(const wg_route_table_t *tbl, uint32_t dest_be)
{
    if (!tbl || !tbl->active || tbl->cidr_count == 0) return false;
    if (dest_is_exempt(tbl, dest_be)) return false;
    return wg_route_table_allows_ip(tbl, dest_be);
}

#ifndef WIREGUARD_HOST_TEST

/* Owned exclusively by lwIP tcpip_thread (no cross-thread locks in hot path). */
static struct netif     *s_wg_netif = NULL;
static wg_route_table_t  s_route_table;

void wg_route_register_netif(struct netif *netif, const wg_route_table_t *tbl)
{
    s_wg_netif = netif;
    if (tbl) {
        s_route_table = *tbl;
    } else {
        wg_route_table_reset(&s_route_table);
    }
}

void wg_route_set_active(bool active)
{
    s_route_table.active = active;
}

void wg_route_set_endpoint_ip(uint32_t endpoint_ip_be)
{
    s_route_table.endpoint_ip_be = endpoint_ip_be;
}

void wg_route_unregister_netif(struct netif *netif)
{
    if (s_wg_netif == netif) {
        s_wg_netif = NULL;
        wg_route_table_reset(&s_route_table);
    }
}

/*
 * Linker-wrapped ESP-IDF lwIP hook (-Wl,--wrap=ip4_route_src_hook).
 *
 * - src != NULL: preserve ESP-IDF source-based routing so replies to Soft-AP,
 *   LAN Ethernet/STA, and inbound WireGuard connections exit the matching netif.
 * - src == NULL: called from ip4_route(dest) AFTER direct subnet matching
 *   (Soft-AP, ETH LAN, STA LAN) and BEFORE netif_default. Routes AllowedIPs
 *   (both split-tunnel CIDRs and full-tunnel 0.0.0.0/0) through wg0 while
 *   keeping the active physical uplink as netif_default.
 */
struct netif *__real_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest);

struct netif *__wrap_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest)
{
    if (src != NULL) {
        return __real_ip4_route_src_hook(src, dest);
    }
    if (dest != NULL && s_wg_netif != NULL &&
        netif_is_up(s_wg_netif) && netif_is_link_up(s_wg_netif) &&
        wg_route_table_matches_dest(&s_route_table, dest->addr)) {
        return s_wg_netif;
    }
    return __real_ip4_route_src_hook(src, dest);
}

#endif /* !WIREGUARD_HOST_TEST */
