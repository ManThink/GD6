#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WG_ROUTE_MAX_CIDRS 8

typedef struct {
    uint32_t network_be;  /* masked network address in network byte order */
    uint32_t mask_be;     /* subnet mask in network byte order */
    uint8_t  prefix;      /* 0..32 */
} wg_cidr_entry_t;

typedef struct {
    bool            active;
    uint32_t        endpoint_ip_be;   /* /32 bypass to prevent routing loop */
    size_t          cidr_count;
    wg_cidr_entry_t cidrs[WG_ROUTE_MAX_CIDRS];
} wg_route_table_t;

uint32_t wg_prefix_to_mask_be(uint8_t prefix);

void wg_route_table_reset(wg_route_table_t *tbl);
bool wg_route_table_add_cidr(wg_route_table_t *tbl, uint32_t ip_be, uint8_t prefix);

/* Pure cryptokey-routing CIDR match (used for inner tunnel packet filtering). */
bool wg_route_table_allows_ip(const wg_route_table_t *tbl, uint32_t ip_be);

/* Outbound lwIP ip4_route hook decision (applies endpoint/loopback/multicast exemptions). */
bool wg_route_table_matches_dest(const wg_route_table_t *tbl, uint32_t dest_be);

#ifndef WIREGUARD_HOST_TEST
struct netif;
/* Must be called on tcpip_thread only. */
void wg_route_register_netif(struct netif *netif, const wg_route_table_t *tbl);
void wg_route_set_active(bool active);
void wg_route_set_endpoint_ip(uint32_t endpoint_ip_be);
void wg_route_unregister_netif(struct netif *netif);
#endif

#ifdef __cplusplus
}
#endif
