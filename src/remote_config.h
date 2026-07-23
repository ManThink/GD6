#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool        enabled;            /* settings.enabled 快照 */
    bool        broker_connected;
    char        broker_uri[160];
    char        last_disconnect_reason[64];
    uint32_t    uptime_s;           /* 自上次 broker 连接起 */

    uint32_t    rx_request_count;   /* 收到的请求数 */
    uint32_t    tx_response_count;  /* 发出的响应数 */
    uint32_t    auth_fail_count;    /* 鉴权失败数 */

    uint64_t    last_request_ms;    /* 最近一次请求（ms since boot） */
    char        last_op[16];        /* 最近一次 op */
} remote_config_status_t;

/** 启动通道（非阻塞）。读 /spiffs/remote_config.json；enabled=false 或空 broker
 *  时只加载不连接。esp-mqtt 自带永久重连。 */
esp_err_t remote_config_start(void);

/** 停止通道：停 mqtt、停 worker、清队列。 */
esp_err_t remote_config_stop(void);

/** 重新加载设置并原地重启通道。 */
esp_err_t remote_config_apply_config(void);

/** 拷出当前状态快照（线程安全）。 */
esp_err_t remote_config_get_status(remote_config_status_t *out);

#ifdef __cplusplus
}
#endif
