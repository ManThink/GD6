#include "mqtt_bridge_config.h"

#include <string.h>
#include <stdlib.h>

#include "esp_log.h"
#include "parson.h"

static const char *TAG = "mqtt_bridge_cfg";

static void copy_str(char *dst, size_t dst_sz, const char *src)
{
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, dst_sz - 1);
    dst[dst_sz - 1] = '\0';
}

void mqtt_bridge_config_defaults(mqtt_bridge_config_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->enabled = false;
    /* leave broker_uri / client_id / credentials empty -- bridge refuses to start
     * with an empty broker_uri so misconfig is obvious instead of silently
     * connecting to localhost or some default. */
    out->qos_up = 0;
    out->qos_dn = 0;
    out->keepalive = MQTT_BRIDGE_DEFAULT_KEEPALIVE;
    out->clean_session = true;
    out->tls.use_bundle = true;
    out->tls.client_auth = false;
    out->local_port_up = MQTT_BRIDGE_DEFAULT_PORT_UP;
    out->local_port_dn = MQTT_BRIDGE_DEFAULT_PORT_DN;
}

esp_err_t mqtt_bridge_config_load(mqtt_bridge_config_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    mqtt_bridge_config_defaults(out);

    JSON_Value *root = json_parse_file(MQTT_BRIDGE_CONFIG_PATH);
    if (!root) {
        ESP_LOGW(TAG, "no %s; using defaults (bridge will not start)", MQTT_BRIDGE_CONFIG_PATH);
        return ESP_OK;
    }
    JSON_Object *o = json_value_get_object(root);
    JSON_Object *c = o ? json_object_get_object(o, "mqtt_bridge") : NULL;
    if (!c) { json_value_free(root); return ESP_OK; }

    JSON_Value *v;
    const char *s;

    if ((v = json_object_get_value(c, "enabled")) && json_value_get_type(v) == JSONBoolean)
        out->enabled = json_object_get_boolean(c, "enabled");

    if ((s = json_object_get_string(c, "broker_uri"))) copy_str(out->broker_uri, sizeof(out->broker_uri), s);
    if ((s = json_object_get_string(c, "client_id"))) copy_str(out->client_id, sizeof(out->client_id), s);
    if ((s = json_object_get_string(c, "username")))  copy_str(out->username,  sizeof(out->username),  s);
    if ((s = json_object_get_string(c, "password")))  copy_str(out->password,  sizeof(out->password),  s);

    if ((v = json_object_get_value(c, "qos_up")) && json_value_get_type(v) == JSONNumber) {
        int q = (int)json_object_get_number(c, "qos_up");
        if (q == 0 || q == 1) out->qos_up = q;
    }
    if ((v = json_object_get_value(c, "qos_dn")) && json_value_get_type(v) == JSONNumber) {
        int q = (int)json_object_get_number(c, "qos_dn");
        if (q == 0 || q == 1) out->qos_dn = q;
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

    if ((v = json_object_get_value(c, "local_port_up")) && json_value_get_type(v) == JSONNumber) {
        int p = (int)json_object_get_number(c, "local_port_up");
        if (p > 0 && p < 65536) out->local_port_up = p;
    }
    if ((v = json_object_get_value(c, "local_port_dn")) && json_value_get_type(v) == JSONNumber) {
        int p = (int)json_object_get_number(c, "local_port_dn");
        if (p > 0 && p < 65536) out->local_port_dn = p;
    }

    json_value_free(root);
    return ESP_OK;
}

esp_err_t mqtt_bridge_config_save(const mqtt_bridge_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;

    JSON_Value  *root = json_value_init_object();
    JSON_Object *o    = json_value_get_object(root);
    json_object_set_value(o, "mqtt_bridge", json_value_init_object());
    JSON_Object *c    = json_object_get_object(o, "mqtt_bridge");

    json_object_set_boolean(c, "enabled",       cfg->enabled);
    json_object_set_string (c, "broker_uri",    cfg->broker_uri);
    json_object_set_string (c, "client_id",     cfg->client_id);
    json_object_set_string (c, "username",      cfg->username);
    json_object_set_string (c, "password",      cfg->password);
    json_object_set_number (c, "qos_up",        cfg->qos_up);
    json_object_set_number (c, "qos_dn",        cfg->qos_dn);
    json_object_set_number (c, "keepalive",     cfg->keepalive);
    json_object_set_boolean(c, "clean_session", cfg->clean_session);

    json_object_set_value(c, "tls", json_value_init_object());
    JSON_Object *tls = json_object_get_object(c, "tls");
    json_object_set_boolean(tls, "use_bundle",  cfg->tls.use_bundle);
    json_object_set_boolean(tls, "client_auth", cfg->tls.client_auth);

    json_object_set_number(c, "local_port_up", cfg->local_port_up);
    json_object_set_number(c, "local_port_dn", cfg->local_port_dn);

    JSON_Status st = json_serialize_to_file(root, MQTT_BRIDGE_CONFIG_PATH);
    json_value_free(root);
    return (st == JSONSuccess) ? ESP_OK : ESP_FAIL;
}
