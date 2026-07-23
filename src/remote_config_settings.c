#include "remote_config_settings.h"

#include <string.h>
#include <stdlib.h>

#include "esp_log.h"
#include "parson.h"

static const char *TAG = "remote_cfg_set";

static void copy_str(char *dst, size_t dst_sz, const char *src)
{
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, dst_sz - 1);
    dst[dst_sz - 1] = '\0';
}

void remote_config_settings_defaults(remote_config_settings_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->enabled = false;
    /* 空 broker_uri -> 通道拒绝启动，misconfig 显式而非静默连本地。 */
    out->qos = 1;
    out->keepalive = REMOTE_CONFIG_DEFAULT_KEEPALIVE;
    out->clean_session = true;
    out->tls.use_bundle = true;
    out->tls.client_auth = false;
}

esp_err_t remote_config_settings_load(remote_config_settings_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    remote_config_settings_defaults(out);

    JSON_Value *root = json_parse_file(REMOTE_CONFIG_PATH);
    if (!root) {
        ESP_LOGW(TAG, "no %s; using defaults (channel will not start)", REMOTE_CONFIG_PATH);
        return ESP_OK;
    }
    JSON_Object *o = json_value_get_object(root);
    JSON_Object *c = o ? json_object_get_object(o, "remote_config") : NULL;
    if (!c) { json_value_free(root); return ESP_OK; }

    JSON_Value *v;
    const char *s;

    if ((v = json_object_get_value(c, "enabled")) && json_value_get_type(v) == JSONBoolean)
        out->enabled = json_object_get_boolean(c, "enabled");

    if ((s = json_object_get_string(c, "broker_uri")))  copy_str(out->broker_uri, sizeof(out->broker_uri), s);
    if ((s = json_object_get_string(c, "client_id")))   copy_str(out->client_id,  sizeof(out->client_id),  s);
    if ((s = json_object_get_string(c, "username")))    copy_str(out->username,   sizeof(out->username),   s);
    if ((s = json_object_get_string(c, "password")))    copy_str(out->password,   sizeof(out->password),   s);

    if ((v = json_object_get_value(c, "qos")) && json_value_get_type(v) == JSONNumber) {
        int q = (int)json_object_get_number(c, "qos");
        if (q == 0 || q == 1) out->qos = q;
    }
    if ((v = json_object_get_value(c, "keepalive")) && json_value_get_type(v) == JSONNumber) {
        int k = (int)json_object_get_number(c, "keepalive");
        if (k >= 5 && k <= 3600) out->keepalive = k;
    }
    if ((v = json_object_get_value(c, "clean_session")) && json_value_get_type(v) == JSONBoolean)
        out->clean_session = json_object_get_boolean(c, "clean_session");

    JSON_Object *tls = json_object_get_object(c, "tls");
    if (tls) {
        if ((v = json_object_get_value(tls, "use_bundle"))  && json_value_get_type(v) == JSONBoolean)
            out->tls.use_bundle = json_object_get_boolean(tls, "use_bundle");
        if ((v = json_object_get_value(tls, "client_auth")) && json_value_get_type(v) == JSONBoolean)
            out->tls.client_auth = json_object_get_boolean(tls, "client_auth");
    }

    if ((s = json_object_get_string(c, "topic_req")))  copy_str(out->topic_req,  sizeof(out->topic_req),  s);
    if ((s = json_object_get_string(c, "topic_resp"))) copy_str(out->topic_resp, sizeof(out->topic_resp), s);

    json_value_free(root);
    return ESP_OK;
}

esp_err_t remote_config_settings_save(const remote_config_settings_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;

    JSON_Value  *root = json_value_init_object();
    JSON_Object *o    = json_value_get_object(root);
    json_object_set_value(o, "remote_config", json_value_init_object());
    JSON_Object *c    = json_object_get_object(o, "remote_config");

    json_object_set_boolean(c, "enabled",       cfg->enabled);
    json_object_set_string (c, "broker_uri",    cfg->broker_uri);
    json_object_set_string (c, "client_id",     cfg->client_id);
    json_object_set_string (c, "username",      cfg->username);
    json_object_set_string (c, "password",      cfg->password);
    json_object_set_number (c, "qos",           cfg->qos);
    json_object_set_number (c, "keepalive",     cfg->keepalive);
    json_object_set_boolean(c, "clean_session", cfg->clean_session);

    json_object_set_value(c, "tls", json_value_init_object());
    JSON_Object *tls = json_object_get_object(c, "tls");
    json_object_set_boolean(tls, "use_bundle",  cfg->tls.use_bundle);
    json_object_set_boolean(tls, "client_auth", cfg->tls.client_auth);

    json_object_set_string(c, "topic_req",  cfg->topic_req);
    json_object_set_string(c, "topic_resp", cfg->topic_resp);

    JSON_Status st = json_serialize_to_file(root, REMOTE_CONFIG_PATH);
    json_value_free(root);
    return (st == JSONSuccess) ? ESP_OK : ESP_FAIL;
}
