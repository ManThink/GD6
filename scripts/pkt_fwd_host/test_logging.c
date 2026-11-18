/* 串口使用真实 vprintf/stdout；仅适配 Windows 的 vsnprintf 返回值。 */
#include <windows.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef void (*pkt_fwd_log_sink_t)(const char *fmt, va_list args);
static CRITICAL_SECTION mirror_lock;
static char mirrored[32768];
static int mirror_calls;
static bool fail_output;

static int host_vprintf(const char *fmt, va_list args) {
    /* 正常路径使用真实 stdout；仅在错误用例中模拟串口写入失败。 */
    return fail_output ? -1 : vprintf(fmt, args);
}

static void sink(const char *fmt, va_list args) {
    EnterCriticalSection(&mirror_lock);
    int len = vsnprintf(mirrored, sizeof(mirrored), fmt, args);
    assert(len > 0 && len < sizeof(mirrored));
    mirror_calls++;
    LeaveCriticalSection(&mirror_lock);
}

static int host_vsnprintf(char *out, size_t cap, const char *fmt, va_list args) {
    /* Windows 截断时返回 -1；newlib/C99 返回完整长度并保证 NUL 结尾。 */
    va_list count;
    va_copy(count, args);
    int required = _vscprintf(fmt, count);
    va_end(count);
    vsnprintf(out, cap, fmt, args);
    if (cap) out[cap - 1] = '\0';
    return required;
}
#define vsnprintf host_vsnprintf
#define vprintf host_vprintf
#include "pkt_fwd_log.inc"
#include "log_payloads.inc"

static void test_short(void) {
    const char *expected = "INFO: count=7 temp=2.50 text=ok %\n";
    int len = pkt_fwd_log_printf("INFO: count=%d temp=%.2f text=%s %%\n", 7, 2.5, "ok");
    assert(len == strlen(expected));
    assert(mirror_calls == 1 && !strcmp(mirrored, expected));
    assert(pkt_fwd_log_printf("%s", "") == 0);
    assert(mirror_calls == 1);
}

static void test_json(const char *json) {
    assert(pkt_fwd_log_printf("\nJSON up: %s\n", json) == strlen(json) + 11);
    assert(mirror_calls == 1 && strlen(mirrored) == strlen(json) + 11);
    assert(!strncmp(mirrored, "\nJSON up: ", 10));
    assert(!strncmp(mirrored + 10, json, strlen(json)));
    assert(!strcmp(mirrored + 10 + strlen(json), "\n"));
    assert(pkt_fwd_log_printf("INFO: next line\n") == 16);
    assert(mirror_calls == 2 && !strcmp(mirrored, "INFO: next line\n"));
}

static void test_no_sink(void) {
    pkt_fwd_set_log_sink(NULL);
    assert(pkt_fwd_log_printf("%s\n", payload) == strlen(payload) + 1);
    assert(mirror_calls == 0);
}

static DWORD WINAPI writer(void *arg) {
    int id = *(int *)arg;
    for (int i = 0; i < 40; i++) {
        int n = pkt_fwd_log_printf("worker=%d,%s,END\n", id, payload);
        assert(n == strlen(payload) + strlen("worker=0,,END\n"));
    }
    return 0;
}

static void test_concurrent(void) {
    int ids[] = {0, 1};
    HANDLE a = CreateThread(NULL, 0, writer, &ids[0], 0, NULL);
    HANDLE b = CreateThread(NULL, 0, writer, &ids[1], 0, NULL);
    assert(WaitForSingleObject(a, 5000) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(b, 5000) == WAIT_OBJECT_0);
    assert(mirror_calls == 80);
    CloseHandle(a);
    CloseHandle(b);
}

static void test_io_error(void) {
    fail_output = true;
    assert(pkt_fwd_log_printf("cannot write\n") < 0);
    assert(mirror_calls == 1 && !strcmp(mirrored, "cannot write\n"));
}

int main(int argc, char **argv) {
    assert(argc == 2);
    InitializeCriticalSection(&mirror_lock);
    pkt_fwd_set_log_sink(sink);
    if (!strcmp(argv[1], "short")) test_short();
    else if (!strcmp(argv[1], "json")) test_json(payload);
    else if (!strcmp(argv[1], "batch")) test_json(batch);
    else if (!strcmp(argv[1], "no_sink")) test_no_sink();
    else if (!strcmp(argv[1], "concurrent")) test_concurrent();
    else if (!strcmp(argv[1], "io_error")) test_io_error();
    else abort();
    fputs("ok\n", stderr);
    return 0;
}
