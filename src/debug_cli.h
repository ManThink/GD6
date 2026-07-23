#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* SPIFFS 已挂载且 auth_init 完成后调用。
 * 启动 stdin 命令任务；失败仅返回错误，不阻断启动。 */
esp_err_t debug_cli_start(void);

#ifdef __cplusplus
}
#endif
