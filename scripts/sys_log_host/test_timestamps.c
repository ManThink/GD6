/* 替换 RTOS、时钟与串口；格式化、解析和环形缓冲使用仓库中的真实实现。 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <assert.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_NO_MEM -1
#define pdTRUE 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(n) (n)
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_DEFAULT 0
#define MALLOC_CAP_8BIT 2
#define ESP_FAIL -2
typedef HANDLE SemaphoreHandle_t;
typedef int (*vprintf_like_t)(const char *, va_list);
static HANDLE xSemaphoreCreateMutex(void) { return CreateSemaphore(NULL, 1, 1, NULL); }
static int xSemaphoreTake(HANDLE h, uint32_t timeout) {
    return WaitForSingleObject(h, timeout == portMAX_DELAY ? 3000 : timeout) == WAIT_OBJECT_0;
}
static void xSemaphoreGive(HANDLE h) { assert(ReleaseSemaphore(h, 1, NULL)); }
static void vSemaphoreDelete(HANDLE h) { CloseHandle(h); }
static size_t live_allocations;
static bool fail_allocation;
static void *heap_caps_malloc(size_t n, int caps) {
    assert(caps & MALLOC_CAP_SPIRAM);
    if (fail_allocation) return NULL;
    void *p = malloc(n);
    if (p) live_allocations++;
    return p;
}
static void heap_caps_free(void *p) { if (p) { live_allocations--; free(p); } }
static uint32_t esp_log_timestamp(void) { return 12345; }

static char uart[1024 * 1024];
static size_t uart_len;
static CRITICAL_SECTION stdout_lock;
static int host_vprintf(const char *fmt, va_list args) {
    int n = vsnprintf(uart + uart_len, sizeof(uart) - uart_len, fmt, args);
    assert(n >= 0 && n < sizeof(uart) - uart_len);
    uart_len += n;
    Sleep(0); /* 在前缀和正文之间让出调度，放大未加锁时的交错窗口。 */
    return n;
}
static vprintf_like_t esp_log_set_vprintf(vprintf_like_t fn) { return host_vprintf; }
static void host_flockfile(FILE *fp) { EnterCriticalSection(&stdout_lock); }
static void host_funlockfile(FILE *fp) { LeaveCriticalSection(&stdout_lock); }
#define flockfile host_flockfile
#define funlockfile host_funlockfile

struct host_timeval { time_t tv_sec; long tv_usec; };
static struct host_timeval clock_now;
static int clock_error;
static int utc_offset_minutes;
static int host_gettimeofday(struct host_timeval *out, void *zone) {
    *out = clock_now;
    return clock_error;
}
static struct tm *host_localtime_r(const time_t *t, struct tm *out) { *out = *localtime(t); return out; }
static int host_vsnprintf(char *out, size_t cap, const char *fmt, va_list args) {
    /* Windows CRT 截断时返回 -1；适配 newlib/C99 的完整长度返回值与 NUL 结尾。 */
    va_list count;
    va_copy(count, args);
    int required = _vscprintf(fmt, count);
    va_end(count);
    vsnprintf(out, cap, fmt, args);
    if (cap) out[cap - 1] = '\0';
    return required;
}
static size_t host_strftime(char *out, size_t cap, const char *fmt, const struct tm *t) {
    /* Windows CRT 的 %z 输出名称；在此适配为 newlib 的数值 UTC 偏移语义。 */
    if (!strcmp(fmt, "%z")) {
        int offset = abs(utc_offset_minutes);
        int n = snprintf(out, cap, "%c%02d%02d", utc_offset_minutes < 0 ? '-' : '+', offset / 60, offset % 60);
        return n >= 0 && n < cap ? n : 0;
    }
    return strftime(out, cap, fmt, t);
}
#define timeval host_timeval
#define gettimeofday host_gettimeofday
#define localtime_r host_localtime_r
#define vsnprintf host_vsnprintf
#define strftime host_strftime
#include "sys_log_types.inc"
#include "sys_log_runtime.inc"
#include "parson.c"

typedef void (*pkt_fwd_log_sink_t)(const char *fmt, va_list args);
#define vprintf host_vprintf
#include "pkt_fwd_log.inc"
#undef vprintf

typedef struct {
    const char *after;
    const char *max;
    char *data;
    size_t len;
    int chunks;
    int fail_chunk;
    bool replace_logs;
} httpd_req_t;
#define WEB_AUTH_GUARD(req) ((void)0)
static int get_query_param(httpd_req_t *req, const char *key, char *out, size_t cap) {
    const char *value = !strcmp(key, "after") ? req->after : req->max;
    if (!value) return ESP_FAIL;
    snprintf(out, cap, "%s", value);
    return ESP_OK;
}
static int httpd_resp_set_type(httpd_req_t *req, const char *type) { return ESP_OK; }
static int httpd_resp_set_hdr(httpd_req_t *req, const char *key, const char *value) { return ESP_OK; }
static int httpd_resp_send_500(httpd_req_t *req) { return ESP_FAIL; }
static int httpd_resp_send_chunk(httpd_req_t *req, const char *data, size_t len) {
    req->chunks++;
    if (req->fail_chunk && req->chunks == req->fail_chunk) return ESP_FAIL;
    if (req->replace_logs) {
        req->replace_logs = false;
        sys_log_clear();
        sys_log_push("replacement");
    }
    req->data = realloc(req->data, req->len + len + 1);
    assert(req->data);
    if (len) memcpy(req->data + req->len, data, len);
    req->len += len;
    req->data[req->len] = '\0';
    return ESP_OK;
}
#include "log_http.inc"

static void zone(const char *value, int offset) {
    char assignment[64];
    snprintf(assignment, sizeof(assignment), "TZ=%s", value);
    assert(_putenv(assignment) == 0);
    _tzset();
    utc_offset_minutes = offset;
}
static int emit(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = sys_log_vprintf(fmt, args);
    va_end(args);
    return n;
}
static size_t read_entries(sys_log_entry_t *entries) {
    const sys_log_entry_t *refs[SYS_LOG_CAPACITY];
    size_t count = sys_log_read_after(0, SYS_LOG_CAPACITY, refs, NULL);
    for (size_t i = 0; i < count; i++) entries[i] = *refs[i];
    sys_log_release(refs, count);
    return count;
}

static void test_unsynced(void) {
    emit("I (%d) main: boot %s\n", 12345, "ready");
    assert(!strcmp(uart, "I (12345) main: boot ready\n"));
    sys_log_entry_t entries[SYS_LOG_CAPACITY];
    assert(read_entries(entries) == 1);
    assert(entries[0].ts_ms == 12345 && !entries[0].local_time[0]);
    assert(!strcmp(entries[0].tag, "main") && !strcmp(entries[0].msg, "boot ready"));
    clock_now.tv_sec = 1794982884;
    clock_error = -1;
    emit("I (12346) main: clock unavailable\n");
    assert(read_entries(entries) == 2 && !entries[1].local_time[0]);
}

static void test_timezone(void) {
    clock_now.tv_sec = 1794982884; /* 2026-11-18 06:21:24 UTC */
    clock_now.tv_usec = 123456;
    zone("CST-8", 480);
    const char *line = "[2026-11-18 14:21:24.123 +0800] W (77) ntp: value=42 text=100%\n";
    assert(emit("W (%d) ntp: value=%d text=%s\n", 77, 42, "100%") == strlen(line));
    assert(!strcmp(uart, line));
    zone("UTC-5:45", 345);
    emit("I (78) ntp: changed\n");
    zone("UTC9:30", -570);
    emit("I (79) ntp: previous day\n");
    sys_log_entry_t entries[SYS_LOG_CAPACITY];
    assert(read_entries(entries) == 3);
    assert(!strcmp(entries[0].local_time, "2026-11-18 14:21:24.123 +0800"));
    assert(!strcmp(entries[1].local_time, "2026-11-18 12:06:24.123 +0545"));
    assert(!strcmp(entries[2].local_time, "2026-11-17 20:51:24.123 -0930"));
    assert(entries[0].level == 'W' && entries[0].ts_ms == 77);
    assert(!strcmp(entries[0].msg, "value=42 text=100%"));
}

static void test_long_busy(void) {
    clock_now.tv_sec = 1794982884;
    char message[1001];
    memset(message, 'x', sizeof(message) - 1);
    message[sizeof(message) - 1] = '\0';
    emit("I (88) test: %s-END\n", message);
    assert(strstr(uart, message) && strstr(uart, "-END\n"));
    assert(xSemaphoreTake(s_mtx, 0));
    emit("I (89) test: busy\n");
    assert(strstr(uart, "] I (89) test: busy\n"));
    xSemaphoreGive(s_mtx);
    sys_log_entry_t entries[SYS_LOG_CAPACITY];
    assert(read_entries(entries) == 1);
    assert(strlen(entries[0].msg) == strlen(message) + 4);
    assert(strstr(entries[0].msg, "-END"));
}

static DWORD WINAPI writer(void *arg) {
    for (int i = 0; i < 40; i++) emit("I (12345) worker: %d\n", i);
    return 0;
}
static void test_concurrent(void) {
    clock_now.tv_sec = 1794982884;
    HANDLE a = CreateThread(NULL, 0, writer, NULL, 0, NULL);
    HANDLE b = CreateThread(NULL, 0, writer, NULL, 0, NULL);
    assert(WaitForSingleObject(a, 5000) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(b, 5000) == WAIT_OBJECT_0);
    const char *prefix = "[2026-11-18 14:21:24.000 +0800] I (12345) worker: ";
    char *p = uart;
    int lines = 0;
    while (*p) {
        assert(!strncmp(p, prefix, strlen(prefix)));
        p += strlen(prefix);
        char *end;
        long n = strtol(p, &end, 10);
        assert(end > p && n >= 0 && n < 40 && *end == '\n');
        p = end + 1;
        lines++;
    }
    assert(lines == 80);
    CloseHandle(a); CloseHandle(b);
}

static void test_pktfwd(void) {
    clock_now.tv_sec = 1794982884;
    sys_log_push("\nINFO: packet one\nWARNING: packet two\r\n");
    sys_log_entry_t entries[SYS_LOG_CAPACITY];
    assert(read_entries(entries) == 2);
    assert(!strcmp(entries[0].local_time, "2026-11-18 14:21:24.000 +0800"));
    assert(!strcmp(entries[0].local_time, entries[1].local_time));
    assert(entries[0].level == 'I' && entries[1].level == 'W');
    assert(!strcmp(entries[0].tag, "pktfwd"));
    assert(entries[0].ts_ms == 12345);
}

static char *long_json(size_t data_len) {
    const char *prefix = "JSON up: {\"data\":\"";
    const char *tail = "\",\"tail\":\"完整 JSON 结束\",\"escaped\":\"\\\"\\n\\\\\"}";
    char *line = malloc(strlen(prefix) + data_len + strlen(tail) + 1);
    assert(line);
    strcpy(line, prefix);
    memset(line + strlen(prefix), 'A', data_len);
    strcpy(line + strlen(prefix) + data_len, tail);
    return line;
}

static void test_full_json(void) {
    clock_now.tv_sec = 1794982884;
    char *line = long_json(150 * 1024);
    pkt_fwd_set_log_sink(sys_log_vpush);
    assert(pkt_fwd_log_printf("\n%s\n", line) == strlen(line) + 2);
    assert(strstr(uart, line));
    httpd_req_t req = {0};
    assert(api_logs_get(&req) == ESP_OK);
    JSON_Value *root = json_parse_string(req.data);
    assert(root);
    JSON_Array *entries = json_object_get_array(json_value_get_object(root), "entries");
    assert(json_array_get_count(entries) == 1);
    JSON_Object *entry = json_array_get_object(entries, 0);
    assert(!strcmp(json_object_get_string(entry, "msg"), line));
    assert(!strcmp(json_object_get_string(entry, "local_time"), "2026-11-18 14:21:24.000 +0800"));
    JSON_Value *payload = json_parse_string(json_object_get_string(entry, "msg") + strlen("JSON up: "));
    assert(payload);
    assert(!strcmp(json_object_get_string(json_value_get_object(payload), "tail"), "完整 JSON 结束"));
    json_value_free(payload);
    json_value_free(root);
    free(req.data);
    /* 下载开始后清空并写入新记录，快照中的旧 JSON 仍须完整。 */
    httpd_req_t download = {0};
    download.replace_logs = true;
    assert(api_logs_download_get(&download) == ESP_OK);
    const char *prefix = "[2026-11-18 14:21:24.000 +0800] 12345 [INFO] pktfwd: ";
    assert(!strncmp(download.data, prefix, strlen(prefix)));
    assert(!strncmp(download.data + strlen(prefix), line, strlen(line)));
    assert(!strcmp(download.data + strlen(prefix) + strlen(line), "\n"));
    free(download.data);
    free(line);
    sys_log_clear();
    assert(live_allocations == 1);
}

static void test_snapshot_budget(void) {
    char *line = long_json(180 * 1024);
    sys_log_push(line);
    const sys_log_entry_t *snapshot[1];
    assert(sys_log_read_after(0, 1, snapshot, NULL) == 1);
    sys_log_push(line);
    fail_allocation = true;
    sys_log_push(line);
    assert(s_count == 2);
    fail_allocation = false;
    sys_log_push(line);
    assert(s_count == 2 && s_bytes <= SYS_LOG_BYTE_BUDGET);
    assert(snapshot[0]->seq == 1 && !strcmp(snapshot[0]->msg, line));
    sys_log_clear();
    assert(live_allocations == 2 && !strcmp(snapshot[0]->msg, line));
    sys_log_release(snapshot, 1);
    assert(live_allocations == 1);
    free(line);
}

static void test_pagination(void) {
    char *line = long_json(80 * 1024);
    sys_log_push(line);
    sys_log_push(line);
    sys_log_push("last complete line");
    httpd_req_t req = {0};
    assert(api_logs_get(&req) == ESP_OK);
    JSON_Value *root = json_parse_string(req.data);
    JSON_Object *obj = json_value_get_object(root);
    assert(json_array_get_count(json_object_get_array(obj, "entries")) == 1);
    assert(json_object_get_number(obj, "last_seq") == 1);
    json_value_free(root);
    free(req.data);
    httpd_req_t next = {0};
    next.after = "1";
    assert(api_logs_get(&next) == ESP_OK);
    root = json_parse_string(next.data);
    obj = json_value_get_object(root);
    JSON_Array *entries = json_object_get_array(obj, "entries");
    assert(json_array_get_count(entries) == 2);
    assert(json_object_get_number(obj, "last_seq") == 3);
    assert(!strcmp(json_object_get_string(json_array_get_object(entries, 0), "msg"), line));
    assert(!strcmp(json_object_get_string(json_array_get_object(entries, 1), "msg"), "last complete line"));
    json_value_free(root);
    free(next.data);
    free(line);
    sys_log_clear();
    for (int i = 0; i < SYS_LOG_CAPACITY + 1; i++) sys_log_push("short");
    const sys_log_entry_t *refs[2];
    uint32_t last;
    assert(sys_log_read_after(0, 2, refs, &last) == 2);
    assert(refs[0]->seq == 5 && refs[1]->seq == 6 && last == 6);
    sys_log_release(refs, 2);
    assert(sys_log_read_after(last, 2, refs, &last) == 2);
    assert(refs[0]->seq == 7 && last == 8);
    sys_log_release(refs, 2);
    sys_log_clear();
    assert(live_allocations == 1);
}

static void test_failure_cleanup(void) {
    char *line = long_json(10000);
    sys_log_push(line);
    fail_allocation = true;
    pkt_fwd_set_log_sink(sys_log_vpush);
    pkt_fwd_log_printf("%s\n", line);
    assert(strstr(uart, line) && s_count == 1);
    fail_allocation = false;
    for (int i = 0; i < 2; i++) {
        httpd_req_t req = {0};
        req.fail_chunk = 2;
        req.replace_logs = true;
        assert((i ? api_logs_download_get(&req) : api_logs_get(&req)) == ESP_FAIL);
        free(req.data);
        sys_log_clear();
        assert(live_allocations == 1);
        sys_log_push(line);
    }
    sys_log_clear();
    assert(live_allocations == 1);
    free(line);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    InitializeCriticalSection(&stdout_lock);
    zone("CST-8", 480);
    assert(sys_log_init() == ESP_OK);
    if (!strcmp(argv[1], "unsynced")) test_unsynced();
    else if (!strcmp(argv[1], "timezone")) test_timezone();
    else if (!strcmp(argv[1], "long_busy")) test_long_busy();
    else if (!strcmp(argv[1], "concurrent")) test_concurrent();
    else if (!strcmp(argv[1], "pktfwd")) test_pktfwd();
    else if (!strcmp(argv[1], "full_json")) test_full_json();
    else if (!strcmp(argv[1], "snapshot_budget")) test_snapshot_budget();
    else if (!strcmp(argv[1], "pagination")) test_pagination();
    else if (!strcmp(argv[1], "failure_cleanup")) test_failure_cleanup();
    else abort();
    puts("ok");
    return 0;
}
