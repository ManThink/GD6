#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** 输出指定启动阶段的内部 RAM 与 PSRAM 指标。 */
void memory_diag_log(const char *stage);

#ifdef __cplusplus
}
#endif
