#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "esp_err.h"

#define SYS_LOG_LOCAL_TIME_LEN 40

typedef struct {
    uint32_t seq;       /* 单调递增序号，从 1 开始 */
    int64_t  ts_ms;     /* 取自 ESP 日志行的 (毫秒) 字段 */
    char     local_time[SYS_LOG_LOCAL_TIME_LEN]; /* 采集时的本地日期时间与偏移；未对时为空 */
    char     level;     /* 'E' 'W' 'I' 'D' 'V' */
    char     tag[16];
    const char *msg;    /* 指向完整正文，读取快照释放前保持有效 */
    size_t   msg_len;
} sys_log_entry_t;

/* 安装 esp_log vprintf 钩子并分配 PSRAM 环形缓冲。 */
esp_err_t sys_log_init(void);

/* 把一条已格式化的日志行写入环形缓冲（线程安全）。供不走 esp_log 的来源使用，
 * 例如 packet forwarder 的 printf/MSG 输出（tag 记为 "pktfwd"，按 ERROR/WARNING
 * 前缀推断级别）。line 可含内嵌 '\n'，会被拆成多条。 */
void sys_log_push(const char *line);

/* 按实际格式化长度接收转发器日志，避免中间定长缓冲截断正文。 */
void sys_log_vpush(const char *fmt, va_list args);

/* 获取 seq > after 的最多 max 条只读快照；发送期间不持有日志锁。
 * *last_seq 返回最后一条实际读取的序号，避免分页跳过日志。
 * 调用方必须用 sys_log_release 释放快照；清空/覆盖缓存不影响已取出的正文。 */
size_t sys_log_read_after(uint32_t after, size_t max, const sys_log_entry_t **out, uint32_t *last_seq);
void sys_log_release(const sys_log_entry_t **entries, size_t count);

/* 清空缓冲（seq 计数不回退）。 */
void sys_log_clear(void);
