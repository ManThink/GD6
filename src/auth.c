#include "auth.h"

#include <string.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "mbedtls/sha256.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "auth";

/* 出厂默认密码：仅在用户从未改密时生效。 */
#define AUTH_DEFAULT_PASSWORD "wifi!0804"

#define AUTH_NVS_NS    "auth"
#define AUTH_KEY_SALT  "pw_salt"
#define AUTH_KEY_HASH  "pw_hash"
#define AUTH_SALT_LEN  16
#define AUTH_HASH_LEN  32
#define AUTH_MAX_TOKENS 4
#define AUTH_TOKEN_HEX_LEN 64
#define AUTH_TOKEN_TTL_US ((int64_t)24 * 3600 * 1000000) /* 24h */

typedef struct {
    char    token[AUTH_TOKEN_HEX_LEN + 1];
    int64_t expires_us;
} token_slot_t;

static token_slot_t      s_tokens[AUTH_MAX_TOKENS];
static SemaphoreHandle_t s_mtx;

static void sha256_salted(const uint8_t *salt, const char *password, uint8_t out[AUTH_HASH_LEN])
{
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0); /* 0 => SHA-256, not SHA-224 */
    mbedtls_sha256_update(&c, salt, AUTH_SALT_LEN);
    mbedtls_sha256_update(&c, (const uint8_t *)password, strlen(password));
    mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
}

static void bytes_to_hex(const uint8_t *in, size_t n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2 * i] = hx[in[i] >> 4]; out[2 * i + 1] = hx[in[i] & 0xf]; }
    out[2 * n] = '\0';
}

esp_err_t auth_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    if (!s_mtx) return ESP_ERR_NO_MEM;
    memset(s_tokens, 0, sizeof(s_tokens));
    return ESP_OK;
}

bool auth_is_using_default(void)
{
    nvs_handle_t h;
    if (nvs_open(AUTH_NVS_NS, NVS_READONLY, &h) != ESP_OK) return true;
    uint8_t buf[AUTH_HASH_LEN];
    size_t len = AUTH_HASH_LEN;
    esp_err_t e = nvs_get_blob(h, AUTH_KEY_HASH, buf, &len);
    nvs_close(h);
    return (e != ESP_OK);
}

bool auth_verify_password(const char *password)
{
    if (!password) return false;

    nvs_handle_t h;
    if (nvs_open(AUTH_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return strcmp(password, AUTH_DEFAULT_PASSWORD) == 0;
    }
    uint8_t salt[AUTH_SALT_LEN], stored[AUTH_HASH_LEN];
    size_t sl = AUTH_SALT_LEN, hl = AUTH_HASH_LEN;
    esp_err_t es = nvs_get_blob(h, AUTH_KEY_SALT, salt, &sl);
    esp_err_t eh = nvs_get_blob(h, AUTH_KEY_HASH, stored, &hl);
    nvs_close(h);
    if (es != ESP_OK || eh != ESP_OK || sl != AUTH_SALT_LEN || hl != AUTH_HASH_LEN) {
        return strcmp(password, AUTH_DEFAULT_PASSWORD) == 0;
    }
    uint8_t calc[AUTH_HASH_LEN];
    sha256_salted(salt, password, calc);
    uint8_t diff = 0;
    for (int i = 0; i < AUTH_HASH_LEN; i++) diff |= (uint8_t)(calc[i] ^ stored[i]);
    return diff == 0;
}

esp_err_t auth_set_password(const char *new_password)
{
    if (!new_password || strlen(new_password) < 8) return ESP_ERR_INVALID_ARG;
    uint8_t salt[AUTH_SALT_LEN], hash[AUTH_HASH_LEN];
    esp_fill_random(salt, AUTH_SALT_LEN);
    sha256_salted(salt, new_password, hash);

    nvs_handle_t h;
    esp_err_t e = nvs_open(AUTH_NVS_NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    e = nvs_set_blob(h, AUTH_KEY_SALT, salt, AUTH_SALT_LEN);
    if (e == ESP_OK) e = nvs_set_blob(h, AUTH_KEY_HASH, hash, AUTH_HASH_LEN);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e;
}

esp_err_t auth_issue_token(char *out, size_t out_sz)
{
    if (!out || out_sz < AUTH_TOKEN_HEX_LEN + 1) return ESP_ERR_INVALID_ARG;
    uint8_t raw[32];
    esp_fill_random(raw, sizeof(raw));
    char tok[AUTH_TOKEN_HEX_LEN + 1];
    bytes_to_hex(raw, sizeof(raw), tok);

    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    int slot = 0;
    int64_t oldest = INT64_MAX;
    for (int i = 0; i < AUTH_MAX_TOKENS; i++) {
        if (s_tokens[i].token[0] == '\0' || s_tokens[i].expires_us <= now) { slot = i; break; }
        if (s_tokens[i].expires_us < oldest) { oldest = s_tokens[i].expires_us; slot = i; }
    }
    strcpy(s_tokens[slot].token, tok);
    s_tokens[slot].expires_us = now + AUTH_TOKEN_TTL_US;
    xSemaphoreGive(s_mtx);

    strcpy(out, tok);
    return ESP_OK;
}

bool auth_check_token(const char *token)
{
    if (!token || strlen(token) != AUTH_TOKEN_HEX_LEN) return false;
    int64_t now = esp_timer_get_time();
    bool ok = false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < AUTH_MAX_TOKENS; i++) {
        if (s_tokens[i].token[0] && s_tokens[i].expires_us > now &&
            strcmp(s_tokens[i].token, token) == 0) {
            s_tokens[i].expires_us = now + AUTH_TOKEN_TTL_US; /* sliding renewal */
            ok = true;
            break;
        }
    }
    xSemaphoreGive(s_mtx);
    return ok;
}

void auth_revoke_token(const char *token)
{
    if (!token) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < AUTH_MAX_TOKENS; i++) {
        if (s_tokens[i].token[0] && strcmp(s_tokens[i].token, token) == 0) {
            memset(&s_tokens[i], 0, sizeof(s_tokens[i]));
            break;
        }
    }
    xSemaphoreGive(s_mtx);
}
