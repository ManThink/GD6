#include "wireguard_config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "parson.h"

#ifndef WIREGUARD_HOST_TEST
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_wireguard.h"
#else
/* Provided by wireguard_proto.h / wg_crypto_util.h in host tests */
#include "crypto/wg_crypto_util.h"
#include "wireguard_proto.h"
#define esp_wireguard_key_valid(k)            wg_key_validate_b64(k)
#define esp_wireguard_derive_public_key(p, o) wg_proto_derive_public_key((p), (o))
#endif

static const char *s_config_path = WIREGUARD_CONFIG_PATH;

#ifndef WIREGUARD_HOST_TEST
static const char *TAG = "wg_cfg";
static StaticSemaphore_t s_cfg_mtx_storage;
static SemaphoreHandle_t s_cfg_mtx;
static portMUX_TYPE s_cfg_mtx_init_lock = portMUX_INITIALIZER_UNLOCKED;

static void cfg_lock(void)
{
    portENTER_CRITICAL(&s_cfg_mtx_init_lock);
    if (!s_cfg_mtx) {
        s_cfg_mtx = xSemaphoreCreateMutexStatic(&s_cfg_mtx_storage);
    }
    portEXIT_CRITICAL(&s_cfg_mtx_init_lock);
    if (s_cfg_mtx) xSemaphoreTake(s_cfg_mtx, portMAX_DELAY);
}

static void cfg_unlock(void)
{
    if (s_cfg_mtx) xSemaphoreGive(s_cfg_mtx);
}
#else
static void cfg_lock(void) {}
static void cfg_unlock(void) {}
#endif

void wireguard_config_set_path_for_test(const char *path)
{
    s_config_path = (path && path[0]) ? path : WIREGUARD_CONFIG_PATH;
}

static bool is_digit_char(char c)
{
    return c >= '0' && c <= '9';
}

static bool parse_ipv4(const char *s, size_t len, uint8_t octets[4])
{
    if (!s || len == 0) return false;
    size_t pos = 0;
    for (int part = 0; part < 4; part++) {
        if (pos >= len || !is_digit_char(s[pos])) return false;
        if (s[pos] == '0' && (pos + 1 < len) && is_digit_char(s[pos + 1])) return false;
        int val = 0;
        int digits = 0;
        while (pos < len && is_digit_char(s[pos])) {
            val = val * 10 + (s[pos] - '0');
            if (val > 255) return false;
            pos++;
            digits++;
            if (digits > 3) return false;
        }
        octets[part] = (uint8_t)val;
        if (part < 3) {
            if (pos >= len || s[pos] != '.') return false;
            pos++;
        }
    }
    return pos == len;
}

bool wireguard_config_host_valid(const char *host)
{
    if (!host) return false;
    size_t n = strlen(host);
    if (n == 0 || n >= WIREGUARD_ENDPOINT_BUF) return false;

    bool only_ip_chars = true;
    for (size_t i = 0; i < n; i++) {
        if (!is_digit_char(host[i]) && host[i] != '.') {
            only_ip_chars = false;
            break;
        }
    }
    if (only_ip_chars) {
        uint8_t oct[4];
        if (!parse_ipv4(host, n, oct)) return false;
        return !(oct[0] == 0 && oct[1] == 0 && oct[2] == 0 && oct[3] == 0);
    }

    size_t label = 0;
    for (size_t i = 0; i < n; i++) {
        char c = host[i];
        if (c == '.') {
            if (label == 0 || label > 63) return false;
            if (host[i - 1] == '-') return false;
            label = 0;
            continue;
        }
        bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit_char(c);
        if (!alnum && c != '-') return false;
        if (label == 0 && c == '-') return false;
        label++;
        if (label > 63) return false;
    }
    return label > 0 && host[n - 1] != '-';
}

bool wireguard_config_parse_cidr(const char *str,
                                 uint32_t *ip_be_out,
                                 uint8_t *prefix_out,
                                 bool allow_zero_prefix,
                                 bool normalize_network,
                                 char *normalized,
                                 size_t norm_sz)
{
    if (!str || str[0] == '\0') return false;

    const char *slash = strchr(str, '/');
    size_t ip_len = slash ? (size_t)(slash - str) : strlen(str);
    uint8_t oct[4];
    if (!parse_ipv4(str, ip_len, oct)) return false;

    uint8_t prefix = 32;
    if (slash) {
        const char *p = slash + 1;
        if (*p == '\0') return false;
        if (*p == '0' && p[1] != '\0') return false;
        int val = 0;
        int digits = 0;
        while (*p) {
            if (!is_digit_char(*p)) return false;
            val = val * 10 + (*p - '0');
            if (val > 32) return false;
            p++;
            digits++;
            if (digits > 2) return false;
        }
        prefix = (uint8_t)val;
    }

    if (!allow_zero_prefix && prefix == 0) return false;

    uint32_t ip_host = ((uint32_t)oct[0] << 24) |
                       ((uint32_t)oct[1] << 16) |
                       ((uint32_t)oct[2] << 8) |
                       ((uint32_t)oct[3]);
    if (normalize_network) {
        uint32_t mask_host = (prefix == 0) ? 0u : (0xffffffffu << (32u - prefix));
        ip_host &= mask_host;
        oct[0] = (uint8_t)((ip_host >> 24) & 0xffu);
        oct[1] = (uint8_t)((ip_host >> 16) & 0xffu);
        oct[2] = (uint8_t)((ip_host >> 8) & 0xffu);
        oct[3] = (uint8_t)(ip_host & 0xffu);
    }

    uint32_t ip_be = 0;
    uint8_t *be_bytes = (uint8_t *)&ip_be;
    be_bytes[0] = oct[0];
    be_bytes[1] = oct[1];
    be_bytes[2] = oct[2];
    be_bytes[3] = oct[3];

    if (ip_be_out) *ip_be_out = ip_be;
    if (prefix_out) *prefix_out = prefix;
    if (normalized && norm_sz > 0) {
        int w = snprintf(normalized, norm_sz, "%u.%u.%u.%u/%u",
                         (unsigned)oct[0], (unsigned)oct[1],
                         (unsigned)oct[2], (unsigned)oct[3],
                         (unsigned)prefix);
        if (w <= 0 || (size_t)w >= norm_sz) return false;
    }
    return true;
}

void wireguard_config_defaults(wireguard_config_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->enabled = false;
    out->listen_port = 0;
    out->mtu = WIREGUARD_DEFAULT_MTU;
    out->peer.port = WIREGUARD_DEFAULT_PORT;
    out->peer.persistent_keepalive = WIREGUARD_DEFAULT_KEEPALIVE;
    strncpy(out->peer.allowed_ips[0], "10.8.0.0/24", WIREGUARD_ADDR_BUF - 1);
    out->peer.allowed_ip_count = 1;
}

static void set_err(char *buf, size_t sz, const char *msg)
{
    if (buf && sz > 0) {
        snprintf(buf, sz, "%s", msg);
    }
}

bool wireguard_config_validate(const wireguard_config_t *cfg,
                               char *err_buf,
                               size_t err_sz)
{
    if (!cfg) {
        set_err(err_buf, err_sz, "missing config");
        return false;
    }

    if (cfg->mtu < WIREGUARD_MIN_MTU || cfg->mtu > WIREGUARD_MAX_MTU) {
        set_err(err_buf, err_sz, "mtu must be between 1280 and 1420");
        return false;
    }

    if (cfg->peer.port == 0) {
        set_err(err_buf, err_sz, "peer.port must be between 1 and 65535");
        return false;
    }

    if (cfg->peer.persistent_keepalive != 0 && cfg->peer.persistent_keepalive < 5) {
        set_err(err_buf, err_sz, "peer.persistent_keepalive must be 0 or 5..65535");
        return false;
    }

    if (cfg->private_key[0] != '\0' && !esp_wireguard_key_valid(cfg->private_key)) {
        set_err(err_buf, err_sz, "invalid private_key (expect 44-char base64)");
        return false;
    }

    if (cfg->peer.public_key[0] != '\0' && !esp_wireguard_key_valid(cfg->peer.public_key)) {
        set_err(err_buf, err_sz, "invalid peer.public_key (expect 44-char base64)");
        return false;
    }

    if (cfg->peer.preshared_key[0] != '\0' && !esp_wireguard_key_valid(cfg->peer.preshared_key)) {
        set_err(err_buf, err_sz, "invalid peer.preshared_key (expect 44-char base64)");
        return false;
    }

    if (cfg->private_key[0] != '\0' && cfg->peer.public_key[0] != '\0') {
        char local_pub[WIREGUARD_KEY_B64_BUF];
        if (esp_wireguard_derive_public_key(cfg->private_key, local_pub) &&
            strcmp(local_pub, cfg->peer.public_key) == 0) {
            set_err(err_buf, err_sz, "peer.public_key cannot equal local public key");
            return false;
        }
    }

    if (cfg->address[0] != '\0') {
        uint32_t ip_be = 0;
        uint8_t prefix = 0;
        if (!wireguard_config_parse_cidr(cfg->address, &ip_be, &prefix, false, false, NULL, 0)) {
            set_err(err_buf, err_sz, "invalid address (expect IPv4 or IPv4/prefix 1..32)");
            return false;
        }
        const uint8_t *b = (const uint8_t *)&ip_be;
        if ((b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0) ||
            b[0] == 127 || (b[0] >= 224)) {
            set_err(err_buf, err_sz, "address must be a unicast non-loopback IPv4");
            return false;
        }
    }

    if (cfg->peer.endpoint[0] != '\0' && !wireguard_config_host_valid(cfg->peer.endpoint)) {
        set_err(err_buf, err_sz, "invalid peer.endpoint hostname or IPv4");
        return false;
    }

    if (cfg->peer.allowed_ip_count > WIREGUARD_MAX_ALLOWED_IPS) {
        set_err(err_buf, err_sz, "too many allowed_ips (max 8)");
        return false;
    }

    char seen[WIREGUARD_MAX_ALLOWED_IPS][WIREGUARD_ADDR_BUF];
    for (size_t i = 0; i < cfg->peer.allowed_ip_count; i++) {
        if (!wireguard_config_parse_cidr(cfg->peer.allowed_ips[i], NULL, NULL,
                                         true, true, seen[i], sizeof(seen[i]))) {
            set_err(err_buf, err_sz, "invalid CIDR in peer.allowed_ips");
            return false;
        }
        for (size_t j = 0; j < i; j++) {
            if (strcmp(seen[j], seen[i]) == 0) {
                set_err(err_buf, err_sz, "duplicate CIDR in peer.allowed_ips");
                return false;
            }
        }
    }

    if (cfg->enabled) {
        if (cfg->private_key[0] == '\0') {
            set_err(err_buf, err_sz, "private_key is required when enabled");
            return false;
        }
        if (cfg->address[0] == '\0') {
            set_err(err_buf, err_sz, "address is required when enabled");
            return false;
        }
        if (cfg->peer.public_key[0] == '\0') {
            set_err(err_buf, err_sz, "peer.public_key is required when enabled");
            return false;
        }
        if (cfg->peer.endpoint[0] == '\0') {
            set_err(err_buf, err_sz, "peer.endpoint is required when enabled");
            return false;
        }
        if (cfg->peer.allowed_ip_count == 0) {
            set_err(err_buf, err_sz, "at least one peer.allowed_ips CIDR is required when enabled");
            return false;
        }
    }

    return true;
}

bool wireguard_config_is_full_tunnel(const wireguard_config_t *cfg)
{
    if (!cfg) return false;
    for (size_t i = 0; i < cfg->peer.allowed_ip_count; i++) {
        uint32_t ip_be = 0;
        uint8_t prefix = 32;
        if (wireguard_config_parse_cidr(cfg->peer.allowed_ips[i], &ip_be, &prefix,
                                        true, true, NULL, 0)) {
            if (prefix == 0 && ip_be == 0) {
                return true;
            }
        }
    }
    return false;
}

static JSON_Value *parse_config_with_backup(const char *path)
{
    JSON_Value *root = json_parse_file(path);
    if (!root) {
        size_t bak_len = strlen(path) + sizeof(".bak");
        char *bak = malloc(bak_len);
        if (bak) {
            snprintf(bak, bak_len, "%s.bak", path);
            root = json_parse_file(bak);
            free(bak);
        }
    }
    return root;
}

static bool write_json_atomic(const JSON_Value *value, const char *filename)
{
    char *serialized = json_serialize_to_string_pretty(value);
    if (!serialized) return false;

    size_t path_size = strlen(filename) + sizeof(".tmp");
    char *tmp_path = malloc(path_size);
    char *bak_path = malloc(path_size);
    if (!tmp_path || !bak_path) {
        free(tmp_path);
        free(bak_path);
        json_free_serialized_string(serialized);
        return false;
    }
    snprintf(tmp_path, path_size, "%s.tmp", filename);
    snprintf(bak_path, path_size, "%s.bak", filename);

    (void)remove(tmp_path);

    struct stat st;
    bool target_exists = (stat(filename, &st) == 0);
    if (target_exists) {
        (void)remove(bak_path);
    } else if (stat(bak_path, &st) == 0) {
        (void)rename(bak_path, filename);
        target_exists = (stat(filename, &st) == 0);
    }

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        free(tmp_path);
        free(bak_path);
        json_free_serialized_string(serialized);
        return false;
    }

    size_t len = strlen(serialized);
    bool wr_ok = (fwrite(serialized, 1, len, fp) == len);
    bool fl_ok = wr_ok && (fflush(fp) == 0);
#ifndef _WIN32
    bool sy_ok = fl_ok && (fsync(fileno(fp)) == 0);
#else
    bool sy_ok = fl_ok;
#endif
    bool cl_ok = (fclose(fp) == 0);

    if (!wr_ok || !fl_ok || !sy_ok || !cl_ok) {
        (void)remove(tmp_path);
        free(tmp_path);
        free(bak_path);
        json_free_serialized_string(serialized);
        return false;
    }

    bool has_bak = false;
    if (target_exists) {
        if (rename(filename, bak_path) == 0) {
            has_bak = true;
        } else {
            (void)remove(tmp_path);
            free(tmp_path);
            free(bak_path);
            json_free_serialized_string(serialized);
            return false;
        }
    }

    if (rename(tmp_path, filename) != 0) {
        if (has_bak) {
            (void)rename(bak_path, filename);
        }
        (void)remove(tmp_path);
        free(tmp_path);
        free(bak_path);
        json_free_serialized_string(serialized);
        return false;
    }

    if (has_bak) {
        (void)remove(bak_path);
    }

    free(tmp_path);
    free(bak_path);
    json_free_serialized_string(serialized);
    return true;
}

static void copy_str(char *dst, size_t dst_sz, const char *src)
{
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (src) {
        strncpy(dst, src, dst_sz - 1);
        dst[dst_sz - 1] = '\0';
    }
}

static bool json_has_type(JSON_Object *obj, const char *key, JSON_Value_Type type)
{
    JSON_Value *v = obj ? json_object_get_value(obj, key) : NULL;
    return v && json_value_get_type(v) == type;
}

esp_err_t wireguard_config_load(wireguard_config_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    wireguard_config_defaults(out);

    cfg_lock();
    JSON_Value *root = parse_config_with_backup(s_config_path);
    cfg_unlock();
    if (!root) {
        return ESP_OK;
    }

    JSON_Object *o = json_value_get_object(root);
    JSON_Object *wg = o ? json_object_get_object(o, "wireguard") : NULL;
    if (!wg) {
        json_value_free(root);
        return ESP_OK;
    }

    if (json_has_type(wg, "enabled", JSONBoolean)) {
        out->enabled = json_object_get_boolean(wg, "enabled") != 0;
    }
    const char *sv = json_object_get_string(wg, "private_key");
    if (sv) copy_str(out->private_key, sizeof(out->private_key), sv);

    sv = json_object_get_string(wg, "address");
    if (sv && sv[0]) {
        char norm[WIREGUARD_ADDR_BUF];
        if (wireguard_config_parse_cidr(sv, NULL, NULL, false, false, norm, sizeof(norm))) {
            copy_str(out->address, sizeof(out->address), norm);
        }
    }

    if (json_has_type(wg, "listen_port", JSONNumber)) {
        double p = json_object_get_number(wg, "listen_port");
        if (p >= 0 && p <= 65535) out->listen_port = (uint16_t)p;
    }
    if (json_has_type(wg, "mtu", JSONNumber)) {
        double m = json_object_get_number(wg, "mtu");
        if (m >= WIREGUARD_MIN_MTU && m <= WIREGUARD_MAX_MTU) out->mtu = (uint16_t)m;
    }

    JSON_Object *peer = json_object_get_object(wg, "peer");
    if (peer) {
        sv = json_object_get_string(peer, "public_key");
        if (sv) copy_str(out->peer.public_key, sizeof(out->peer.public_key), sv);

        sv = json_object_get_string(peer, "preshared_key");
        if (sv) copy_str(out->peer.preshared_key, sizeof(out->peer.preshared_key), sv);

        sv = json_object_get_string(peer, "endpoint");
        if (sv) copy_str(out->peer.endpoint, sizeof(out->peer.endpoint), sv);

        if (json_has_type(peer, "port", JSONNumber)) {
            double p = json_object_get_number(peer, "port");
            if (p >= 1 && p <= 65535) out->peer.port = (uint16_t)p;
        }
        if (json_has_type(peer, "persistent_keepalive", JSONNumber)) {
            double k = json_object_get_number(peer, "persistent_keepalive");
            if (k == 0 || (k >= 5 && k <= 65535)) {
                out->peer.persistent_keepalive = (uint16_t)k;
            }
        }

        JSON_Array *arr = json_object_get_array(peer, "allowed_ips");
        if (arr) {
            out->peer.allowed_ip_count = 0;
            size_t n = json_array_get_count(arr);
            for (size_t i = 0; i < n && out->peer.allowed_ip_count < WIREGUARD_MAX_ALLOWED_IPS; i++) {
                const char *entry = json_array_get_string(arr, i);
                char norm[WIREGUARD_ADDR_BUF];
                if (!entry || !wireguard_config_parse_cidr(entry, NULL, NULL, true, true, norm, sizeof(norm))) {
                    continue;
                }
                bool dup = false;
                for (size_t j = 0; j < out->peer.allowed_ip_count; j++) {
                    if (strcmp(out->peer.allowed_ips[j], norm) == 0) {
                        dup = true;
                        break;
                    }
                }
                if (!dup) {
                    copy_str(out->peer.allowed_ips[out->peer.allowed_ip_count++], WIREGUARD_ADDR_BUF, norm);
                }
            }
        }
    }

    json_value_free(root);
    return ESP_OK;
}

esp_err_t wireguard_config_save(const wireguard_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    char err_msg[96];
    if (!wireguard_config_validate(cfg, err_msg, sizeof(err_msg))) {
#ifndef WIREGUARD_HOST_TEST
        ESP_LOGE(TAG, "refusing to save invalid config: %s", err_msg);
#endif
        return ESP_ERR_INVALID_ARG;
    }

    JSON_Value *root = json_value_init_object();
    JSON_Value *wg_v = json_value_init_object();
    JSON_Value *peer_v = json_value_init_object();
    JSON_Value *allowed_v = json_value_init_array();
    if (!root || !wg_v || !peer_v || !allowed_v) {
        json_value_free(root);
        json_value_free(wg_v);
        json_value_free(peer_v);
        json_value_free(allowed_v);
        return ESP_ERR_NO_MEM;
    }

    JSON_Object *wg = json_value_get_object(wg_v);
    JSON_Object *peer = json_value_get_object(peer_v);
    JSON_Array *allowed = json_value_get_array(allowed_v);

    char norm_addr[WIREGUARD_ADDR_BUF] = {0};
    if (cfg->address[0] != '\0') {
        (void)wireguard_config_parse_cidr(cfg->address, NULL, NULL, false, false,
                                          norm_addr, sizeof(norm_addr));
    }

    json_object_set_boolean(wg, "enabled", cfg->enabled);
    json_object_set_string(wg, "private_key", cfg->private_key);
    json_object_set_string(wg, "address", norm_addr);
    json_object_set_number(wg, "listen_port", cfg->listen_port);
    json_object_set_number(wg, "mtu", cfg->mtu);

    json_object_set_string(peer, "public_key", cfg->peer.public_key);
    json_object_set_string(peer, "preshared_key", cfg->peer.preshared_key);
    json_object_set_string(peer, "endpoint", cfg->peer.endpoint);
    json_object_set_number(peer, "port", cfg->peer.port);
    json_object_set_number(peer, "persistent_keepalive", cfg->peer.persistent_keepalive);

    for (size_t i = 0; i < cfg->peer.allowed_ip_count; i++) {
        char norm[WIREGUARD_ADDR_BUF];
        if (wireguard_config_parse_cidr(cfg->peer.allowed_ips[i], NULL, NULL,
                                        true, true, norm, sizeof(norm))) {
            json_array_append_string(allowed, norm);
        }
    }

    json_object_set_value(peer, "allowed_ips", allowed_v);
    json_object_set_value(wg, "peer", peer_v);
    json_object_set_value(json_value_get_object(root), "wireguard", wg_v);

    cfg_lock();
    bool ok = write_json_atomic(root, s_config_path);
    cfg_unlock();

    json_value_free(root);
    return ok ? ESP_OK : ESP_FAIL;
}
