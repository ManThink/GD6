#pragma once

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

typedef struct {
    uint32_t seq;       /* 单调递增序号，从 1 开始 */
    int64_t  ts_ms;     /* 取自 ESP 日志行的 (毫秒) 字段 */
    char     level;     /* 'E' 'W' 'I' 'D' 'V' */
    char     tag[16];
    char     msg[200];
} sys_log_entry_t;

/* 安装 esp_log vprintf 钩子并分配 PSRAM 环形缓冲。 */
esp_err_t sys_log_init(void);

/* 把一条已格式化的日志行写入环形缓冲（线程安全）。供不走 esp_log 的来源使用，
 * 例如 packet forwarder 的 printf/MSG 输出（tag 记为 "pktfwd"，按 ERROR/WARNING
 * 前缀推断级别）。line 可含内嵌 '\n'，会被拆成多条。 */
void sys_log_push(const char *line);

/* 拷出 seq > after 的最多 max 条（按时间升序）到 out；返回拷贝条数，
 * *last_seq 回填当前最大 seq（供增量轮询）。 */
size_t sys_log_read_after(uint32_t after, size_t max, sys_log_entry_t *out, uint32_t *last_seq);

/* 清空缓冲（seq 计数不回退）。 */
void sys_log_clear(void);
