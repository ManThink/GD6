#include "sys_log.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define SYS_LOG_CAPACITY 200

static sys_log_entry_t  *s_buf;        /* ring of SYS_LOG_CAPACITY */
static size_t            s_head;       /* next write index */
static size_t            s_count;      /* valid entries */
static uint32_t          s_seq;        /* last assigned seq */
static SemaphoreHandle_t s_mtx;
static vprintf_like_t    s_orig_vprintf;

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
    strncpy(e->msg, p, sizeof(e->msg) - 1);
    e->msg[sizeof(e->msg) - 1] = '\0';
}

/* 调用方须持有 s_mtx。分配序号并写入环形缓冲。 */
static void ring_insert_locked(sys_log_entry_t *e)
{
    e->seq = ++s_seq;
    s_buf[s_head] = *e;
    s_head = (s_head + 1) % SYS_LOG_CAPACITY;
    if (s_count < SYS_LOG_CAPACITY) s_count++;
}

/* 由行首前缀推断级别（pktfwd 行如 "ERROR: ...", "WARNING: ...", "INFO: ..."）。 */
static char pktfwd_level(const char *s)
{
    if (strncmp(s, "ERROR", 5) == 0)   return 'E';
    if (strncmp(s, "WARNING", 7) == 0) return 'W';
    if (strncmp(s, "DEBUG", 5) == 0)   return 'D';
    return 'I';
}

static int sys_log_vprintf(const char *fmt, va_list args)
{
    /* 先透传到 UART（用 va_list 副本，原 args 给原始 vprintf）。 */
    va_list ap2;
    va_copy(ap2, args);
    int ret = s_orig_vprintf ? s_orig_vprintf(fmt, args) : 0;

    if (s_buf && s_mtx) {
        /* 钩子跑在任意任务栈上（含 2304B 的 sys_evt），不能在栈帧里放大缓冲。
         * 拿不到锁就丢弃该行的缓冲副本（不阻塞 UART 路径），拿到锁后用锁保护的
         * 静态缓冲复用，避免 ~500B 栈占用导致小栈任务溢出。 */
        if (xSemaphoreTake(s_mtx, 0) == pdTRUE) {
            static char            tmp[256];
            static sys_log_entry_t e;
            int len = vsnprintf(tmp, sizeof(tmp), fmt, ap2);
            if (len > 0) {
                strip_ansi(tmp);
                memset(&e, 0, sizeof(e));
                parse_line(tmp, &e);
                if (e.msg[0]) ring_insert_locked(&e);
            }
            xSemaphoreGive(s_mtx);
        }
    }
    va_end(ap2);
    return ret;
}

void sys_log_push(const char *line)
{
    if (!line || !s_buf || !s_mtx) return;

    /* pktfwd 工作线程是普通任务（12KB 栈），可短暂等锁而非丢弃，确保突发的统计
     * 上报不丢行；读路径只在锁内做几次 memcpy，竞争窗口极小。 */
    if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(20)) != pdTRUE) return;

    static char tmp[256];
    strncpy(tmp, line, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    strip_ansi(tmp);

    int64_t ts = (int64_t)esp_log_timestamp();

    /* 按内嵌 '\n' 拆行：pktfwd 偶尔在一次调用里输出前导 '\n' 或多行块。 */
    for (char *seg = tmp; ; ) {
        char *nl = strchr(seg, '\n');
        if (nl) *nl = '\0';
        size_t sl = strlen(seg);
        while (sl && seg[sl - 1] == '\r') seg[--sl] = '\0';
        if (seg[0]) {
            static sys_log_entry_t e;
            memset(&e, 0, sizeof(e));
            e.level = pktfwd_level(seg);
            strncpy(e.tag, "pktfwd", sizeof(e.tag) - 1);
            e.ts_ms = ts;
            strncpy(e.msg, seg, sizeof(e.msg) - 1);
            e.msg[sizeof(e.msg) - 1] = '\0';
            ring_insert_locked(&e);
        }
        if (!nl) break;
        seg = nl + 1;
    }

    xSemaphoreGive(s_mtx);
}

esp_err_t sys_log_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    if (!s_mtx) return ESP_ERR_NO_MEM;
    s_buf = heap_caps_malloc(sizeof(sys_log_entry_t) * SYS_LOG_CAPACITY, MALLOC_CAP_SPIRAM);
    if (!s_buf) s_buf = heap_caps_malloc(sizeof(sys_log_entry_t) * SYS_LOG_CAPACITY, MALLOC_CAP_DEFAULT);
    if (!s_buf) { vSemaphoreDelete(s_mtx); s_mtx = NULL; return ESP_ERR_NO_MEM; }
    s_head = 0; s_count = 0; s_seq = 0;
    s_orig_vprintf = esp_log_set_vprintf(sys_log_vprintf);
    return ESP_OK;
}

size_t sys_log_read_after(uint32_t after, size_t max, sys_log_entry_t *out, uint32_t *last_seq)
{
    size_t produced = 0;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (last_seq) *last_seq = s_seq;
    size_t start = (s_head + SYS_LOG_CAPACITY - s_count) % SYS_LOG_CAPACITY;
    for (size_t i = 0; i < s_count && produced < max; i++) {
        size_t idx = (start + i) % SYS_LOG_CAPACITY;
        if (s_buf[idx].seq > after) out[produced++] = s_buf[idx];
    }
    xSemaphoreGive(s_mtx);
    return produced;
}

void sys_log_clear(void)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_head = 0;
    s_count = 0;
    xSemaphoreGive(s_mtx);
}
