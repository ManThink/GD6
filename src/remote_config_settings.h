#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define REMOTE_CONFIG_PATH          "/spiffs/remote_config.json"
#define REMOTE_CONFIG_CA_PATH       "/spiffs/remote_cfg_ca.pem"
#define REMOTE_CONFIG_CLIENT_CRT_PATH "/spiffs/remote_cfg_client.crt"
#define REMOTE_CONFIG_CLIENT_KEY_PATH "/spiffs/remote_cfg_client.key"

#define REMOTE_CONFIG_DEFAULT_KEEPALIVE 60

typedef struct {
    bool use_bundle;    /* true: ESP-IDF 证书包；false: ca_path 文件 */
    bool client_auth;   /* true: 加载客户端 cert+key 做 mTLS */
} remote_config_tls_t;

typedef struct {
    bool                enabled;
    char                broker_uri[160];    /* mqtt:// 或 mqtts:// */
    char                client_id[64];      /* 空 -> 运行时用 "<gateway_ID>-cfg" */
    char                username[64];       /* 也是 topic 模板里的 {user} 段 */
    char                password[64];       /* MQTT broker 凭据（非设备登录密码！） */
    int                 qos;                /* 0 或 1 */
    int                 keepalive;          /* 秒 */
    bool                clean_session;
    remote_config_tls_t tls;
    char                topic_req[128];     /* 空 -> 用默认模板 */
    char                topic_resp[128];    /* 空 -> 用默认模板 */
} remote_config_settings_t;

/** 从 SPIFFS 读取；文件缺失返回 OK + defaults。 */
esp_err_t remote_config_settings_load(remote_config_settings_t *out);

/** 写入 SPIFFS。 */
esp_err_t remote_config_settings_save(const remote_config_settings_t *cfg);

/** 原地填默认值。 */
void remote_config_settings_defaults(remote_config_settings_t *out);

#ifdef __cplusplus
}
#endif
