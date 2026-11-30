idf_component_register(
    SRCS
        "src/crypto/wg_crypto_util.c"
        "src/crypto/wg_blake2s.c"
        "src/crypto/wg_chachapoly.c"
        "src/crypto/wg_x25519.c"
        "src/wireguard_proto.c"
        "src/wireguard_route.c"
        "src/wireguardif.c"
    INCLUDE_DIRS
        "include"
    PRIV_INCLUDE_DIRS
        "src"
    REQUIRES
        lwip
        esp_netif
        esp_hw_support
        esp_timer
        freertos
)

# Wrap ESP-IDF's default ip4_route_src_hook so AllowedIPs (both split-tunnel
# CIDRs and full-tunnel 0.0.0.0/0) route via wg0 after direct local subnet
# matching (Soft-AP / LAN) and before netif_default (active physical uplink).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ip4_route_src_hook")
