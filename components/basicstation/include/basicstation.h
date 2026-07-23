#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* 跑 BasicStation 平台无关 selftest（纯逻辑）+ 经 ral_lgw 一次 SX1302 bring-up。
 * 前置：SPIFFS 已挂载；调用线程须有足够栈（≥12KB）。
 * 返回 ESP_OK 全通过；ESP_FAIL 任一项失败（详情见串口日志）。
 * 与 pkt_fwd 互斥：不可与运行中的 packet forwarder 同时占用 SX1302。 */
esp_err_t basicstation_selftest(void);

/* 跑 BasicStation station：连 TTN（wss/TLS）跑通上下行。
 * 前置：SPIFFS 已挂载且 /spiffs/{tc.uri,tc.trust,tc.key} 就位；上行链路已拿到 IP；
 *       调用须在独立任务里（栈 ≥16KB），本函数进入 aio_loop() 不返回。
 * 与 pkt_fwd / selftest 互斥：不可与运行中的 packet forwarder 同时占用 SX1302。 */
esp_err_t basicstation_run(void);

/* —— station 运行/连接态（供 src/ 的 /api/status 与 fault_alarm 消费）——
 * station 未启动时返回安全默认（false/0）。实现见 platform-esp/station_status.c。 */

/* station 任务是否已进入 aio_loop（常驻）。 */
bool basicstation_is_running(void);

/* 当前是否已连上 LNS（上游 sys_inState(SYSIS_TC_CONNECTED/DISCONNECTED) 驱动）。 */
bool basicstation_tc_connected(void);

/* 距上次「连接→断开」跳变的毫秒数；当前已连接时返回 0。 */
uint32_t basicstation_tc_disconnected_ms(void);

#ifdef __cplusplus
}
#endif
