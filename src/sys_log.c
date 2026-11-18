#include "sys_log.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define SYS_LOG_CAPACITY 200
/* 只按整条日志淘汰；可容纳转发器约 140 KiB 的最大批量 JSON。 */
#define SYS_LOG_BYTE_BUDGET (512 * 1024)

typedef struct {
    sys_log_entry_t entry;            /* 放在首成员，快照指针可还原所属记录 */
    size_t refs;
    size_t bytes;
    char text[];
} sys_log_record_t;

static sys_log_record_t **s_buf;
static size_t            s_head;       /* next write index */
static size_t            s_count;      /* valid entries */
static size_t            s_bytes;
static uint32_t          s_seq;        /* last assigned seq */
static SemaphoreHandle_t s_mtx;
static vprintf_like_t    s_orig_vprintf;

/* 与上行时间戳采用相同的有效时钟下限；不把启动后的 1970 年时间当作真实日期。 */
#define SYS_LOG_VALID_EPOCH 1577836800LL

static void format_local_time(char out[SYS_LOG_LOCAL_TIME_LEN])
{
    struct timeval now;
    struct tm local;
    out[0] = '\0';
    if (gettimeofday(&now, NULL) != 0 || now.tv_sec < SYS_LOG_VALID_EPOCH) return;
    if (!localtime_r(&now.tv_sec, &local)) return;
    size_t n = strftime(out, SYS_LOG_LOCAL_TIME_LEN, "%Y-%m-%d %H:%M:%S", &local);
    if (!n) { out[0] = '\0'; return; }
    int written = snprintf(out + n, SYS_LOG_LOCAL_TIME_LEN - n, ".%03ld ", (long)(now.tv_usec / 1000));
    if (written < 0 || (size_t)written >= SYS_LOG_LOCAL_TIME_LEN - n) {
        out[0] = '\0';
        return;
    }
    n += (size_t)written;
    if (!strftime(out + n, SYS_LOG_LOCAL_TIME_LEN - n, "%z", &local)) out[0] = '\0';
}

/* 直接调用原日志输出，避免前缀再次进入 esp_log 钩子。 */
static int original_printf(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int result = s_orig_vprintf ? s_orig_vprintf(fmt, args) : 0;
    va_end(args);
    return result;
}

/* 原地剥除 ANSI 颜色转义 (\033[...m)。 */
static void strip_ansi(char *s)
{
    char *w = s;
    for (char *r = s; *r; ) {
        if (r[0] == '\033' && r[1] == '[') {
            r += 2;
            while (*r && *r != 'm') r++;
            if (*r == 'm') r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

/* 解析 "I (12345) tag: message" → 各字段；解析失败则整行作 msg。 */
static void parse_line(char *line, sys_log_entry_t *e)
{
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';

    e->level = 'I';
    strcpy(e->tag, "?");
    e->ts_ms = 0;

    char *p = line;
    char lvl = p[0];
    if ((lvl == 'E' || lvl == 'W' || lvl == 'I' || lvl == 'D' || lvl == 'V') &&
        p[1] == ' ' && p[2] == '(') {
        e->level = lvl;
        p += 3;                       /* skip "X (" */
        e->ts_ms = strtoll(p, &p, 10);
        if (*p == ')') p++;
        if (*p == ' ') p++;
        char *colon = strstr(p, ": ");
        if (colon) {
            size_t tl = (size_t)(colon - p);
            if (tl > sizeof(e->tag) - 1) tl = sizeof(e->tag) - 1;
            memcpy(e->tag, p, tl);
            e->tag[tl] = '\0';
            p = colon + 2;
        }
    }
    e->msg = p;
    e->msg_len = strlen(p);
}

/* 以下记录生命周期操作均在 s_mtx 内；慢速下载只持引用，不阻塞写入。 */
static void record_release_locked(sys_log_record_t *record)
{
    if (--record->refs == 0) heap_caps_free(record);
}

static void ring_evict_locked(void)
{
    size_t oldest = (s_head + SYS_LOG_CAPACITY - s_count) % SYS_LOG_CAPACITY;
    sys_log_record_t *record = s_buf[oldest];
    s_bytes -= record->bytes;
    s_buf[oldest] = NULL;
    s_count--;
    record_release_locked(record);
}

/* 由行首前缀推断级别（pktfwd 行如 "ERROR: ...", "WARNING: ...", "INFO: ..."）。 */
static char pktfwd_level(const char *s)
{
    if (strncmp(s, "ERROR", 5) == 0)   return 'E';
    if (strncmp(s, "WARNING", 7) == 0) return 'W';
    if (strncmp(s, "DEBUG", 5) == 0)   return 'D';
    return 'I';
}

static void capture_line_locked(const char *line, size_t len, bool esp_log,
                                int64_t ts, const char *local_time)
{
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
    if (!len || len + 1 > SYS_LOG_BYTE_BUDGET - sizeof(sys_log_record_t)) return;
    size_t bytes = sizeof(sys_log_record_t) + len + 1;
    sys_log_record_t *record = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!record) return; /* 内存不足时整条丢弃，不生成残缺 JSON，也不挤占内部任务堆。 */
    memset(&record->entry, 0, sizeof(record->entry));
    record->refs = 1;
    record->bytes = bytes;
    memcpy(record->text, line, len);
    record->text[len] = '\0';
    strip_ansi(record->text);
    sys_log_entry_t *e = &record->entry;
    if (esp_log) {
        parse_line(record->text, e);
    } else {
        e->level = pktfwd_level(record->text);
        strcpy(e->tag, "pktfwd");
        e->ts_ms = ts;
        e->msg = record->text;
        e->msg_len = strlen(e->msg);
    }
    if (!e->msg_len) { heap_caps_free(record); return; }
    strcpy(e->local_time, local_time);
    /* 新记录完整就绪后才淘汰旧记录，分配失败不能先清掉已有日志。 */
    while (s_count && (s_count == SYS_LOG_CAPACITY || s_bytes + bytes > SYS_LOG_BYTE_BUDGET)) {
        ring_evict_locked();
    }
    e->seq = ++s_seq;
    s_buf[s_head] = record;
    s_head = (s_head + 1) % SYS_LOG_CAPACITY;
    s_count++;
    s_bytes += bytes;
}

static void capture_text_locked(const char *text, bool esp_log, const char *local_time)
{
    if (esp_log) {
        capture_line_locked(text, strlen(text), true, 0, local_time);
        return;
    }
    int64_t ts = (int64_t)esp_log_timestamp();
    for (const char *seg = text; *seg; ) {
        const char *nl = strchr(seg, '\n');
        capture_line_locked(seg, nl ? (size_t)(nl - seg) : strlen(seg), false, ts, local_time);
        if (!nl) break;
        seg = nl + 1;
    }
}

static void capture_format_locked(const char *fmt, va_list args, bool esp_log, const char *local_time)
{
    va_list measure;
    va_copy(measure, args);
    int len = vsnprintf(NULL, 0, fmt, measure);
    va_end(measure);
    if (len <= 0 || (size_t)len >= SYS_LOG_BYTE_BUDGET) return;
    char *text = heap_caps_malloc((size_t)len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!text) return;
    if (vsnprintf(text, (size_t)len + 1, fmt, args) == len) {
        capture_text_locked(text, esp_log, local_time);
    }
    heap_caps_free(text);
}

static int sys_log_vprintf(const char *fmt, va_list args)
{
    char local_time[SYS_LOG_LOCAL_TIME_LEN];
    format_local_time(local_time);
    /* 保留原始全文与启动毫秒数。stdout 的递归锁避免多任务的前缀和正文交错；
     * 输出完成后才取环形缓冲锁，不把 UART 等待放进缓冲临界区。 */
    va_list ap2;
    va_copy(ap2, args);
    flockfile(stdout);
    int prefix_len = local_time[0] ? original_printf("[%s] ", local_time) : 0;
    int ret = s_orig_vprintf ? s_orig_vprintf(fmt, args) : 0;
    funlockfile(stdout);

    if (s_buf && s_mtx) {
        /* 钩子可能运行在小栈任务上，正文仅在 PSRAM 中分配。
         * 拿不到锁则丢弃整条缓存副本，不影响串口全文输出。 */
        if (xSemaphoreTake(s_mtx, 0) == pdTRUE) {
            capture_format_locked(fmt, ap2, true, local_time);
            xSemaphoreGive(s_mtx);
        }
    }
    va_end(ap2);
    return ret < 0 ? ret : (prefix_len < 0 ? prefix_len : prefix_len + ret);
}

void sys_log_push(const char *line)
{
    if (!line || !s_buf || !s_mtx) return;
    if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(20)) != pdTRUE) return;
    char local_time[SYS_LOG_LOCAL_TIME_LEN];
    format_local_time(local_time);
    capture_text_locked(line, false, local_time);
    xSemaphoreGive(s_mtx);
}

void sys_log_vpush(const char *fmt, va_list args)
{
    if (!s_buf || !s_mtx) return;
    if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(20)) != pdTRUE) return;
    char local_time[SYS_LOG_LOCAL_TIME_LEN];
    format_local_time(local_time);
    capture_format_locked(fmt, args, false, local_time);
    xSemaphoreGive(s_mtx);
}

esp_err_t sys_log_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    if (!s_mtx) return ESP_ERR_NO_MEM;
    s_buf = heap_caps_malloc(sizeof(*s_buf) * SYS_LOG_CAPACITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buf) { vSemaphoreDelete(s_mtx); s_mtx = NULL; return ESP_ERR_NO_MEM; }
    memset(s_buf, 0, sizeof(*s_buf) * SYS_LOG_CAPACITY);
    s_head = 0; s_count = 0; s_seq = 0; s_bytes = 0;
    s_orig_vprintf = esp_log_set_vprintf(sys_log_vprintf);
    return ESP_OK;
}

size_t sys_log_read_after(uint32_t after, size_t max, const sys_log_entry_t **out, uint32_t *last_seq)
{
    size_t produced = 0;
    if (!s_mtx || !s_buf) { if (last_seq) *last_seq = 0; return 0; }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (last_seq) *last_seq = s_seq;
    size_t start = (s_head + SYS_LOG_CAPACITY - s_count) % SYS_LOG_CAPACITY;
    for (size_t i = 0; i < s_count && produced < max; i++) {
        size_t idx = (start + i) % SYS_LOG_CAPACITY;
        sys_log_record_t *record = s_buf[idx];
        if (record->entry.seq > after) {
            record->refs++;
            out[produced++] = &record->entry;
        }
    }
    if (produced && last_seq) *last_seq = out[produced - 1]->seq;
    xSemaphoreGive(s_mtx);
    return produced;
}

void sys_log_release(const sys_log_entry_t **entries, size_t count)
{
    if (!count) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (size_t i = 0; i < count; i++) record_release_locked((sys_log_record_t *)entries[i]);
    xSemaphoreGive(s_mtx);
}

void sys_log_clear(void)
{
    if (!s_mtx || !s_buf) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    while (s_count) ring_evict_locked();
    s_head = 0;
    s_count = 0;
    xSemaphoreGive(s_mtx);
}
