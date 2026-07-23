#ifndef FACTORY_RESET_H
#define FACTORY_RESET_H

#include "esp_err.h"

/* 配置 GPIO48 按键（低电平有效，双边沿中断）+ 安装 ISR + 启动 worker 任务。
 * 连续按住 >= 2 s 开 WiFi AP；>= 5 s 恢复出厂：嵌入默认值覆盖配置 JSON + 清 NVS auth + 重启。
 * 恢复 global_conf.json 时保留当前 gateway_ID（不覆盖产线/串口写入的 EUI）。
 * 非致命：失败仅返回错误码，调用方告警即可。 */
esp_err_t factory_reset_init(void);

#endif /* FACTORY_RESET_H */
