/* 主机替身仅模拟 RTOS、SNTP 和调度；NTP、RPC 与文件替换使用生成的实际函数。 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <setjmp.h>
#include <assert.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#include "parson.c"
#include "ntp_constants.h"

#undef NTP_CONFIG_PATH
#define NTP_CONFIG_PATH "ntp_config.json"
#define CONFIG_LWIP_SNTP_MAX_SERVERS NTP_SERVER_SLOTS
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_TIMEOUT -2
#define ESP_ERR_INVALID_ARG -3
#define ESP_ERR_NO_MEM -4
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(value) (value)
#define tskNO_AFFINITY 0
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
static bool fail_setenv;
static int host_setenv(const char *key, const char *value, int overwrite)
{
    if (fail_setenv) return -1;
    char assignment[64];
    snprintf(assignment, sizeof(assignment), "%s=%s", key, value);
    return _putenv(assignment);
}
#define setenv host_setenv
#define tzset _tzset
#define strcasecmp _stricmp
typedef int esp_err_t;
typedef struct { HANDLE handle; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
static CRITICAL_SECTION critical;
static void host_unlock(void);
#define taskENTER_CRITICAL(mux) EnterCriticalSection(&critical)
#define taskEXIT_CRITICAL(mux) host_unlock()

static SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *storage);
static SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *storage);
static int xSemaphoreTake(SemaphoreHandle_t semaphore, uint32_t timeout);
static int xSemaphoreGive(SemaphoreHandle_t semaphore);
static int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, unsigned stack,
                                 void *arg, int priority, void *task, int core);
static void vTaskDelete(void *task);
esp_err_t ethernet_w5500_sntp_sync(uint32_t timeout_ms);

typedef struct {
    size_t num_of_servers;
    const char *servers[NTP_SERVER_SLOTS];
    bool start;
    void *sync_cb;
} esp_sntp_config_t;
#define ESP_SNTP_SERVER_LIST(...) { __VA_ARGS__ }
#define ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(count, names) \
    { .num_of_servers = (count), .servers = names, .start = true }
static esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *config);
static esp_err_t esp_netif_sntp_sync_wait(uint32_t timeout);
static void esp_netif_sntp_deinit(void);
static const char *esp_err_to_name(int err) { return "test"; }
static struct tm *localtime_r(const time_t *now, struct tm *out)
{
    *out = *localtime(now);
    return out;
}

static bool fail_fsync;
static int host_fsync(int fd) { return fail_fsync ? -1 : 0; }
static int host_fclose(FILE *fp);
#define fsync host_fsync
#define fclose host_fclose
#include "ntp_runtime.inc"
#include "ntp_rpc.inc"
#undef fclose

static void (*unlock_hook)(void);
static void (*sync_hook)(void);
static void (*backoff_hook)(void);
static jmp_buf worker_exit;
static int deleted_tasks, spawned_tasks, sync_attempts, deinit_calls;
static int init_error, wait_error;
static const char *server_slots[NTP_SERVER_SLOTS];
static int current_server;
static bool record_commits;
static char applied_hosts[2][NTP_SERVER_LEN];
static size_t applied_count;
static HANDLE writer_closed, contender_waiting;
static DWORD writer_id, contender_id;
static bool close_barrier;
static int writer_status, contender_status;
static bool contender_reads;
static char read_host[NTP_SERVER_LEN];
static char read_timezone[NTP_TIMEZONE_LEN];

static void host_unlock(void)
{
    LeaveCriticalSection(&critical);
    if (unlock_hook) unlock_hook();
}

static SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *storage)
{
    /* 使用不可递归的令牌，确保漏解锁会让下一次调用失败。 */
    storage->handle = CreateSemaphore(NULL, 1, 1, NULL);
    assert(storage->handle);
    return storage;
}

static SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *storage)
{
    storage->handle = CreateSemaphore(NULL, 0, 1, NULL);
    assert(storage->handle);
    return storage;
}

static int xSemaphoreTake(SemaphoreHandle_t semaphore, uint32_t timeout)
{
    assert(semaphore && semaphore->handle);
    if (semaphore == s_ntp_config_lock && GetCurrentThreadId() == contender_id) {
        SetEvent(contender_waiting);
    }
    if (semaphore == s_sntp_wake && timeout && backoff_hook) {
        void (*hook)(void) = backoff_hook;
        backoff_hook = NULL;
        hook();
    }
    DWORD result = WaitForSingleObject(semaphore->handle,
                                      timeout == portMAX_DELAY ? 3000 : timeout);
    if (timeout == portMAX_DELAY) assert(result == WAIT_OBJECT_0);
    return result == WAIT_OBJECT_0;
}

static void saved_host(char *out)
{
    JSON_Value *root = json_parse_file(NTP_CONFIG_PATH);
    assert(root);
    JSON_Array *servers = json_object_dotget_array(json_value_get_object(root), "ntp.servers");
    const char *host = json_array_get_string(servers, 0);
    assert(host);
    strcpy(out, host);
    json_value_free(root);
}

static int xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    assert(semaphore && semaphore->handle);
    if (semaphore == s_sntp_wake && record_commits) {
        assert(applied_count < 2);
        saved_host(applied_hosts[applied_count++]);
    }
    return ReleaseSemaphore(semaphore->handle, 1, NULL);
}

static int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, unsigned stack,
                                 void *arg, int priority, void *task, int core)
{
    spawned_tasks++;
    return pdPASS;
}

static void vTaskDelete(void *task)
{
    deleted_tasks++;
    longjmp(worker_exit, 1);
}

static esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *config)
{
    if (init_error) return init_error;
    /* 与 IDF 5.5.3 一致：仅覆盖前 num_of_servers 项，保留当前索引。 */
    for (size_t i = 0; i < config->num_of_servers; i++) server_slots[i] = config->servers[i];
    return ESP_OK;
}

static esp_err_t esp_netif_sntp_sync_wait(uint32_t timeout)
{
    sync_attempts++;
    if (sync_hook) {
        void (*hook)(void) = sync_hook;
        sync_hook = NULL;
        hook();
    }
    assert(server_slots[current_server] && server_slots[current_server][0]);
    return wait_error;
}

static void esp_netif_sntp_deinit(void)
{
    /* 与 lwIP 一致：不清除名称和当前索引。 */
    deinit_calls++;
}

static int host_fclose(FILE *fp)
{
    int result = fclose(fp);
    if (close_barrier && GetCurrentThreadId() == writer_id) {
        close_barrier = false;
        SetEvent(writer_closed);
        assert(WaitForSingleObject(contender_waiting, 3000) == WAIT_OBJECT_0);
    }
    return result;
}

static void store(const char *servers)
{
    FILE *fp = fopen(NTP_CONFIG_PATH, "wb");
    assert(fp);
    fprintf(fp, "{\"ntp\":{\"servers\":%s}}", servers);
    fclose(fp);
}

static int put_body(const char *body)
{
    char *response = NULL;
    int status = 0;
    assert(cr_ntp_set(body, &response, &status) == ESP_OK);
    free(response);
    return status;
}

static int put(const char *servers)
{
    char body[1024];
    snprintf(body, sizeof(body), "{\"servers\":%s}", servers);
    return put_body(body);
}

static void assert_timezone(const char *expected)
{
    char *response = NULL;
    int status = 0;
    assert(cr_ntp_get(&response, &status) == ESP_OK && status == 200);
    JSON_Value *root = json_parse_string(response);
    assert(root);
    assert(!strcmp(json_object_get_string(json_value_get_object(root), "timezone"), expected));
    json_value_free(root);
    free(response);
    assert(!strcmp(getenv("TZ"), expected));
}

static void test_timezone(void)
{
    /* 旧配置没有 timezone，离线启动也恢复北京时间。 */
    store("[\"old.example\"]");
    assert(ethernet_w5500_ntp_init_timezone() == ESP_OK);
    assert_timezone("CST-8");
    assert(put_body("{\"servers\":[\"new.example\"],\"timezone\":\"UTC-5:30\"}") == 200);
    assert_timezone("UTC-5:30");
    /* 保存即改变本地时间，无需等待 SNTP。 */
    time_t epoch = 1794982884;
    struct tm local;
    localtime_r(&epoch, &local);
    assert(local.tm_hour == 11 && local.tm_min == 51);
    wait_error = ESP_FAIL;
    assert(ethernet_w5500_sntp_sync(1) == ESP_ERR_TIMEOUT);
    assert_timezone("UTC-5:30");
    wait_error = 0;
    assert(ethernet_w5500_sntp_sync(1) == ESP_OK);
    assert_timezone("UTC-5:30");
    /* 模拟重启后 TZ 丢失，再从磁盘恢复；旧客户端更新服务器保留时区。 */
    assert(setenv("TZ", "UTC0", 1) == 0);
    tzset();
    assert(ethernet_w5500_ntp_init_timezone() == ESP_OK);
    assert(put("[\"legacy.example\"]") == 200);
    assert_timezone("UTC-5:30");
    assert(rename(NTP_CONFIG_PATH, NTP_CONFIG_PATH ".bak") == 0);
    assert(ethernet_w5500_ntp_init_timezone() == ESP_OK);
    assert_timezone("UTC-5:30");
    FILE *fp = fopen(NTP_CONFIG_PATH, "wb");
    assert(fp);
    fputs("{\"ntp\":{\"servers\":[\"old.example\"],\"timezone\":\"bad-zone\"}}", fp);
    fclose(fp);
    assert(ethernet_w5500_ntp_init_timezone() == ESP_OK);
    assert_timezone("CST-8");
}

static void test_invalid_timezone(void)
{
    const char *invalid[] = {"null", "123", "true", "[]", "{}", "\"\"",
        "\"Asia/Shanghai\"", "\"UTC-15\"", "\"UTC-5:99\"", "\"UTC0 garbage\""};
    store("[\"old.example\"]");
    assert(ethernet_w5500_ntp_init_timezone() == ESP_OK);
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        char body[256];
        snprintf(body, sizeof(body), "{\"servers\":[\"bad.example\"],\"timezone\":%s}", invalid[i]);
        assert(put_body(body) == 400);
        assert_timezone("CST-8");
    }
    assert(s_sntp_cfg_gen == 0 && spawned_tasks == 0);
    char current[NTP_SERVER_LEN];
    saved_host(current);
    assert(!strcmp(current, "old.example"));
}

static void test_timezone_failure(void)
{
    store("[\"old.example\"]");
    assert(ethernet_w5500_ntp_init_timezone() == ESP_OK);
    const char *body = "{\"servers\":[\"new.example\"],\"timezone\":\"UTC0\"}";
    fail_fsync = true;
    assert(put_body(body) == 500);
    assert_timezone("CST-8");
    assert(s_sntp_cfg_gen == 0);
    fail_fsync = false;
    fail_setenv = true;
    assert(put_body(body) == 500);
    assert(!strcmp(getenv("TZ"), "CST-8"));
    fail_setenv = false;
    assert(ethernet_w5500_ntp_init_timezone() == ESP_OK);
    assert_timezone("UTC0");
}

static void run_worker(void)
{
    if (!setjmp(worker_exit)) sntp_retry_task(NULL);
}

static void test_servers(void)
{
    store("[\"old.example\",\"old-backup.example\",\"old-pool.example\"]");
    assert(ethernet_w5500_sntp_sync(15000) == ESP_OK);
    current_server = 2;
    store("[\"new.example\",\"backup.example\"]");
    assert(ethernet_w5500_sntp_sync(15000) == ESP_OK);
    assert(!strcmp(server_slots[0], "new.example"));
    assert(!strcmp(server_slots[1], "backup.example"));
    assert(!strcmp(server_slots[2], "new.example"));
    store("[\"single.example\"]");
    assert(ethernet_w5500_sntp_sync(15000) == ESP_OK);
    for (size_t i = 0; i < NTP_SERVER_SLOTS; i++) {
        assert(!strcmp(server_slots[i], "single.example"));
        /* 指针必须属于持久存储，不能指向已返回调用的栈。 */
        assert(server_slots[i] >= &s_sntp_hosts[0][0]);
        assert(server_slots[i] < &s_sntp_hosts[0][0] + sizeof(s_sntp_hosts));
    }
}

static void test_sync_failures(void)
{
    init_error = ESP_FAIL;
    assert(ethernet_w5500_sntp_sync(15000) == ESP_FAIL);
    assert(deinit_calls == 0);
    init_error = 0;
    wait_error = ESP_FAIL;
    assert(ethernet_w5500_sntp_sync(15000) == ESP_ERR_TIMEOUT);
    assert(deinit_calls == 1);
    wait_error = 0;
    assert(ethernet_w5500_sntp_sync(15000) == ESP_OK);
    assert(deinit_calls == 2);
}

static void complete_before_wakeup(void)
{
    if (s_sntp_cfg_gen == 0) return;
    unlock_hook = NULL;
    run_worker();
}

static void test_exit_wakeup(void)
{
    s_sntp_pending = true;
    unlock_hook = complete_before_wakeup;
    ethernet_w5500_sntp_config_changed();
    assert(deleted_tasks == 1);
    assert(xSemaphoreTake(s_sntp_wake, 0) == pdTRUE);
    assert(spawned_tasks == 1);
}

static void change_during_sync(void)
{
    assert(put_body("{\"servers\":[\"changed.example\"],\"timezone\":\"UTC0\"}") == 200);
}

static void test_generation(void)
{
    sntp_init_sync_objects();
    s_sntp_pending = true;
    sync_hook = change_during_sync;
    run_worker();
    assert(sync_attempts == 2);
    assert(s_sntp_synced && !s_sntp_pending);
    assert(spawned_tasks == 0);
    assert(!strcmp(server_slots[0], "changed.example"));
    assert_timezone("UTC0");
}

static void change_during_backoff(void)
{
    wait_error = 0;
    assert(put("[\"reachable.example\"]") == 200);
}

static void test_backoff(void)
{
    sntp_init_sync_objects();
    s_sntp_pending = true;
    wait_error = ESP_FAIL;
    backoff_hook = change_during_backoff;
    run_worker();
    assert(sync_attempts == 2 && deleted_tasks == 1);
    assert(!strcmp(server_slots[0], "reachable.example"));
}

static DWORD WINAPI writer(void *arg)
{
    writer_id = GetCurrentThreadId();
    writer_status = put_body("{\"servers\":[\"a.example\"],\"timezone\":\"UTC-5:45\"}");
    return 0;
}

static DWORD WINAPI contender(void *arg)
{
    contender_id = GetCurrentThreadId();
    assert(WaitForSingleObject(writer_closed, 3000) == WAIT_OBJECT_0);
    if (contender_reads) {
        char hosts[NTP_SERVER_SLOTS][NTP_SERVER_LEN];
        size_t count = 0;
        assert(ethernet_w5500_ntp_load(hosts, &count, read_timezone) == ESP_OK);
        assert(count == 1);
        strcpy(read_host, hosts[0]);
    } else {
        contender_status = put("[\"b.example\"]");
    }
    return 0;
}

static void test_concurrent(bool read_only)
{
    sntp_init_sync_objects();
    store("[\"old.example\"]");
    writer_closed = CreateEvent(NULL, TRUE, FALSE, NULL);
    contender_waiting = CreateEvent(NULL, TRUE, FALSE, NULL);
    contender_reads = read_only;
    record_commits = true;
    close_barrier = true;
    HANDLE a = CreateThread(NULL, 0, writer, NULL, 0, NULL);
    HANDLE b = CreateThread(NULL, 0, contender, NULL, 0, NULL);
    assert(WaitForSingleObject(a, 4000) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(b, 4000) == WAIT_OBJECT_0);
    assert(writer_status == 200);
    assert(!strcmp(applied_hosts[0], "a.example"));
    if (read_only) {
        assert(applied_count == 1);
        assert(!strcmp(read_host, "a.example"));
        assert(!strcmp(read_timezone, "UTC-5:45"));
    } else {
        assert(contender_status == 200 && applied_count == 2);
        assert(!strcmp(applied_hosts[1], "b.example"));
        char current[NTP_SERVER_LEN];
        saved_host(current);
        assert(!strcmp(current, "b.example"));
    }
    assert_timezone("UTC-5:45");
    assert(access(NTP_CONFIG_PATH ".tmp", 0) != 0);
    assert(access(NTP_CONFIG_PATH ".bak", 0) != 0);
    CloseHandle(a); CloseHandle(b);
    CloseHandle(writer_closed); CloseHandle(contender_waiting);
}

static void test_write_failure(void)
{
    store("[\"old.example\"]");
    fail_fsync = true;
    assert(put("[\"failed.example\"]") == 500);
    assert(s_sntp_cfg_gen == 0 && spawned_tasks == 0);
    char current[NTP_SERVER_LEN];
    saved_host(current);
    assert(!strcmp(current, "old.example"));
    fail_fsync = false;
    assert(put("[\"saved.example\"]") == 200);
    saved_host(current);
    assert(!strcmp(current, "saved.example"));
    assert(s_sntp_cfg_gen == 1);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    InitializeCriticalSection(&critical);
    if (!strcmp(argv[1], "servers")) test_servers();
    else if (!strcmp(argv[1], "sync_failures")) test_sync_failures();
    else if (!strcmp(argv[1], "exit_wakeup")) test_exit_wakeup();
    else if (!strcmp(argv[1], "generation")) test_generation();
    else if (!strcmp(argv[1], "backoff")) test_backoff();
    else if (!strcmp(argv[1], "concurrent_writes")) test_concurrent(false);
    else if (!strcmp(argv[1], "concurrent_read")) test_concurrent(true);
    else if (!strcmp(argv[1], "write_failure")) test_write_failure();
    else if (!strcmp(argv[1], "timezone")) test_timezone();
    else if (!strcmp(argv[1], "invalid_timezone")) test_invalid_timezone();
    else if (!strcmp(argv[1], "timezone_failure")) test_timezone_failure();
    else abort();
    puts("ok");
    return 0;
}
