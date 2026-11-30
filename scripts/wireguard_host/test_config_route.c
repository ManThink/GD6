#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/wg_crypto_util.h"
#include "wireguard_proto.h"
#include "wireguard_route.h"
#include "wireguard_config.h"

static int g_fails = 0;
static uint64_t g_rng = 0x1122334455667788ULL;

void wg_random_bytes(uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        g_rng = g_rng * 6364136223846793005ULL + 1ULL;
        out[i] = (uint8_t)(g_rng >> 56);
    }
}

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

static uint32_t ip4_be(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    uint32_t v;
    uint8_t *p = (uint8_t *)&v;
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
    return v;
}

static void test_cidr_parsing(void)
{
    uint32_t ip = 0;
    uint8_t pref = 0;
    char norm[WIREGUARD_ADDR_BUF];

    expect(wireguard_config_parse_cidr("10.8.0.2/24", &ip, &pref, false, false, norm, sizeof(norm)),
           "parse 10.8.0.2/24");
    expect(ip == ip4_be(10, 8, 0, 2) && pref == 24 && strcmp(norm, "10.8.0.2/24") == 0,
           "exact address preserved");

    expect(wireguard_config_parse_cidr("10.8.0.2", &ip, &pref, false, false, norm, sizeof(norm)),
           "bare IP normalized to /32");
    expect(pref == 32 && strcmp(norm, "10.8.0.2/32") == 0, "bare IP -> /32");

    expect(wireguard_config_parse_cidr("10.8.0.25/24", &ip, &pref, true, true, norm, sizeof(norm)),
           "network normalization");
    expect(ip == ip4_be(10, 8, 0, 0) && strcmp(norm, "10.8.0.0/24") == 0, "host bits masked");

    expect(wireguard_config_parse_cidr("0.0.0.0/0", &ip, &pref, true, true, norm, sizeof(norm)),
           "allow 0.0.0.0/0 when allow_zero_prefix=true");
    expect(!wireguard_config_parse_cidr("0.0.0.0/0", &ip, &pref, false, false, norm, sizeof(norm)),
           "reject /0 for local address");

    expect(!wireguard_config_parse_cidr("01.2.3.4/24", NULL, NULL, true, true, NULL, 0),
           "reject leading zero octet");
    expect(!wireguard_config_parse_cidr("10.8.0.1/33", NULL, NULL, true, true, NULL, 0),
           "reject prefix > 32");
    expect(!wireguard_config_parse_cidr("10.8.0.1/08", NULL, NULL, true, true, NULL, 0),
           "reject leading zero prefix");
    expect(!wireguard_config_parse_cidr("256.0.0.1/24", NULL, NULL, true, true, NULL, 0),
           "reject octet > 255");
}

static void test_route_table(void)
{
    wg_route_table_t tbl;
    wg_route_table_reset(&tbl);
    tbl.active = true;
    tbl.endpoint_ip_be = ip4_be(203, 0, 113, 10);

    /* Split-tunnel CIDRs */
    expect(wg_route_table_add_cidr(&tbl, ip4_be(10, 8, 0, 0), 24), "add 10.8.0.0/24");
    expect(wg_route_table_add_cidr(&tbl, ip4_be(172, 16, 5, 1), 16), "add 172.16.0.0/16");

    expect(wg_route_table_matches_dest(&tbl, ip4_be(10, 8, 0, 1)), "split matches tunnel subnet");
    expect(wg_route_table_matches_dest(&tbl, ip4_be(172, 16, 99, 4)), "split matches secondary CIDR");
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(8, 8, 8, 8)), "split leaves public IP on uplink");
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(203, 0, 113, 10)), "endpoint IP always bypassed");

    /* Inactive (link_down) -> fail-open */
    tbl.active = false;
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(10, 8, 0, 1)), "link_down routes nothing into wg0");

    /* Full-tunnel 0.0.0.0/0 */
    wg_route_table_reset(&tbl);
    tbl.active = true;
    tbl.endpoint_ip_be = ip4_be(203, 0, 113, 10);
    expect(wg_route_table_add_cidr(&tbl, ip4_be(0, 0, 0, 0), 0), "add 0.0.0.0/0");

    expect(wg_route_table_matches_dest(&tbl, ip4_be(8, 8, 8, 8)), "full tunnel routes internet");
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(203, 0, 113, 10)), "full tunnel bypasses endpoint IP (no loop)");
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(127, 0, 0, 1)), "full tunnel bypasses loopback");
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(169, 254, 1, 1)), "full tunnel bypasses link-local");
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(224, 0, 0, 251)), "full tunnel bypasses multicast");
    expect(!wg_route_table_matches_dest(&tbl, ip4_be(255, 255, 255, 255)), "full tunnel bypasses broadcast");
}

static void test_config_validation_and_persistence(const char *cfg_path)
{
    wireguard_config_set_path_for_test(cfg_path);

    char priv_a[WG_KEY_B64_LEN + 1], pub_a[WG_KEY_B64_LEN + 1];
    char priv_b[WG_KEY_B64_LEN + 1], pub_b[WG_KEY_B64_LEN + 1];
    char psk[WG_KEY_B64_LEN + 1], dummy_pub[WG_KEY_B64_LEN + 1];
    expect(wg_proto_generate_keypair(priv_a, pub_a), "gen A");
    expect(wg_proto_generate_keypair(priv_b, pub_b), "gen B");
    expect(wg_proto_generate_keypair(psk, dummy_pub), "gen PSK");

    wireguard_config_t cfg;
    wireguard_config_defaults(&cfg);
    char err[96];

    /* Disabled default is valid */
    expect(wireguard_config_validate(&cfg, err, sizeof(err)), "default disabled config valid");

    /* Enabling without required fields must fail */
    cfg.enabled = true;
    expect(!wireguard_config_validate(&cfg, err, sizeof(err)), "enabled without keys rejected");

    /* Fill valid fields */
    strcpy(cfg.private_key, priv_a);
    strcpy(cfg.address, "10.8.0.2/24");
    strcpy(cfg.peer.public_key, pub_b);
    strcpy(cfg.peer.preshared_key, psk);
    strcpy(cfg.peer.endpoint, "vpn.example.com");
    cfg.peer.port = 51820;
    strcpy(cfg.peer.allowed_ips[0], "10.8.0.0/24");
    strcpy(cfg.peer.allowed_ips[1], "0.0.0.0/0");
    cfg.peer.allowed_ip_count = 2;

    expect(wireguard_config_validate(&cfg, err, sizeof(err)), "full valid config passes");
    expect(wireguard_config_is_full_tunnel(&cfg), "detects full tunnel");

    /* Peer pubkey == local pubkey rejected */
    strcpy(cfg.peer.public_key, pub_a);
    expect(!wireguard_config_validate(&cfg, err, sizeof(err)), "reject peer pubkey == local pubkey");
    strcpy(cfg.peer.public_key, pub_b);

    /* Duplicate CIDR rejected */
    strcpy(cfg.peer.allowed_ips[1], "10.8.0.5/24");
    expect(!wireguard_config_validate(&cfg, err, sizeof(err)), "reject duplicate normalized CIDR");
    strcpy(cfg.peer.allowed_ips[1], "172.16.0.0/16");
    expect(!wireguard_config_is_full_tunnel(&cfg), "split tunnel detected");

    /* Save and reload */
    expect(wireguard_config_save(&cfg) == ESP_OK, "save succeeds");
    wireguard_config_t loaded;
    expect(wireguard_config_load(&loaded) == ESP_OK, "load succeeds");
    expect(loaded.enabled == true, "enabled persisted");
    expect(strcmp(loaded.private_key, priv_a) == 0, "private_key persisted");
    expect(strcmp(loaded.address, "10.8.0.2/24") == 0, "address persisted");
    expect(strcmp(loaded.peer.public_key, pub_b) == 0, "peer pubkey persisted");
    expect(strcmp(loaded.peer.preshared_key, psk) == 0, "psk persisted");
    expect(loaded.peer.allowed_ip_count == 2 &&
           strcmp(loaded.peer.allowed_ips[1], "172.16.0.0/16") == 0,
           "allowed_ips persisted");

    /* Backup fallback when primary file is removed and only .bak exists */
    char bak_path[512];
    snprintf(bak_path, sizeof(bak_path), "%s.bak", cfg_path);
    expect(rename(cfg_path, bak_path) == 0, "move primary to .bak");
    wireguard_config_t from_bak;
    expect(wireguard_config_load(&from_bak) == ESP_OK, "load falls back to .bak");
    expect(from_bak.enabled == true && strcmp(from_bak.address, "10.8.0.2/24") == 0,
           "backup content recovered");
}

int main(int argc, char **argv)
{
    const char *cfg_path = (argc > 1) ? argv[1] : "wg_test_cfg.json";
    test_cidr_parsing();
    test_route_table();
    test_config_validation_and_persistence(cfg_path);

    if (g_fails) {
        fprintf(stderr, "%d test(s) failed\n", g_fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
