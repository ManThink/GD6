#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 共享配置核心。
 *
 * 以前内联在 web_server.c 各 PUT/GET handler 里的「解析 → 校验 → 落盘 →
 * 应用运行时副作用」逻辑集中到这里，让 REST API 与 MQTT 远程配置通道驱动
 * 完全相同的行为（零重复）。
 *
 * 契约：
 *  - domain ∈ "ethernet" | "wifi" | "lora" | "cellular" | "mqtt_bridge" | "ntp" | "wireguard"
 *  - 只读状态 domain ∈ "status" | "cellular_status" | "mqtt_bridge_status" | "wireguard_status"
 *  - 每次调用都把 *resp_json 置为堆缓冲（调用方必须 free()，仅分配失败时为
 *    NULL），*status 置为 HTTP 风格状态码（200 / 400 / 401 / 404 / 500）。
 *  - 只要产出了响应（含错误响应）就返回 ESP_OK；连响应都分配不出才 ESP_FAIL。
 */
esp_err_t config_rpc_get(const char *domain, char **resp_json, int *status);
esp_err_t config_rpc_set(const char *domain, const char *body_json,
                         char **resp_json, int *status);

/* restart：type ∈ "lora" | "system"。
 *  - "lora"  ：同步执行 pkt_fwd stop / SX1302 复位 / start（可能阻塞约 30 s），
 *              报告结果。
 *  - "system"：仅校验并返回 {"restarting":true}；调用方必须在响应送达后再
 *              esp_restart()。仅该情况下 *reboot_after_send 置 true。 */
esp_err_t config_rpc_restart(const char *type, char **resp_json, int *status,
                             bool *reboot_after_send);

/* 调度后台 pkt_fwd 重启（SX1302 硬复位 + start）。导出以便尚未迁移的少数
 * web handler 共用同一实现。 */
esp_err_t config_rpc_schedule_pkt_fwd_restart(void);

/* 调度冷重启（延时 ~1.5s 让响应送达后 esp_restart）。供切换上行驱动用。 */
void config_rpc_schedule_reboot(void);

#ifdef __cplusplus
}
#endif
