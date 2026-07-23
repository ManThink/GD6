#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 故障报警灯：GPIO38 高电平有效。网络异常或 LoRa 异常时常亮，正常时熄灭。
 * 初始化时配置 GPIO 并常驻一个 1Hz 轮询任务驱动 LED。init 失败非致命。 */
esp_err_t fault_alarm_init(void);

/* 报警判定的输入快照（每秒采集一次）。 */
typedef struct {
    uint32_t uptime_s;              /* 自 fault_alarm 任务启动起的秒数 */
    uint32_t no_uplink_streak_s;    /* 连续无任一上行链路的秒数 */
    /* —— pktfwd 分支输入（is_station 时忽略）—— */
    bool     pkt_fwd_running;       /* packet forwarder 任务是否在运行 */
    bool     mqtt_active;           /* MQTT bridge 是否启用并已启动 */
    bool     mqtt_broker_connected; /* MQTT 模式下是否已连上远端 broker */
    int64_t  lora_ack_age_ms;       /* 直连模式下距上次服务器 ACK 的毫秒数 */
    /* —— 驱动选择 + station 分支输入（!is_station 时忽略）—— */
    bool     is_station;            /* uplink_driver == UPLINK_STATION */
    bool     station_running;       /* BasicStation 任务已进 aio_loop */
    bool     station_tc_connected;  /* 当前已连 LNS */
    uint32_t station_tc_disc_ms;    /* 距上次断开 LNS 的毫秒数（连接中为 0） */
} fault_inputs_t;

/* 纯判定函数（无副作用）：返回是否应点亮报警灯。
 * 抽出以便独立推理/审查；驱动 GPIO 的副作用留在任务里。 */
bool fault_alarm_eval(const fault_inputs_t *in);

#ifdef __cplusplus
}
#endif
