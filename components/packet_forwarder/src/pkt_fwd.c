#include "pkt_fwd.h"
#include "pkt_fwd_exit.h"

#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <pthread.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_pthread.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static const char *TAG = "pkt_fwd";

/* From lora_pkt_fwd.c */
extern volatile bool exit_sig;
extern volatile bool quit_sig;
extern int lora_pkt_fwd_main(void);
extern void    lora_pkt_fwd_set_ack_clock(int64_t us);
extern int64_t lora_pkt_fwd_last_ack_us(void);

static TaskHandle_t s_task = NULL;
static SemaphoreHandle_t s_exit_sem = NULL;

/* lora_pkt_fwd.c：wrapper 在 pthread_create 之前 abort 时回收 GPS/socket/SX1302。 */
void pkt_fwd_wrapper_abort_cleanup(void);

void pkt_fwd_exit_current_task(void)
{
    /* s_task 是 xTaskCreate 出来的 wrapper，worker 才是 pthread。
     * s_task == NULL 只会发生在句柄写回之前，那时还没有 worker。 */
    if (s_task == NULL ||
        pkt_fwd_task_is_wrapper(xTaskGetCurrentTaskHandle(), s_task)) {
        pkt_fwd_wrapper_abort_cleanup();
        ESP_LOGW(TAG, "pkt_fwd main aborted -- wrapper task exiting");
        s_task = NULL;
        if (s_exit_sem) {
            xSemaphoreGive(s_exit_sem);
        }
        vTaskDelete(NULL);
        return;
    }
    pthread_exit(NULL);
}

static void pkt_fwd_task(void *arg) {
    (void)arg;
    /* 优先级高于 app_main 时，任务可能在 xTaskCreate 写回 s_task 之前就运行。
     * exit() 分流依赖 s_task == 当前句柄，这里先钉死。 */
    s_task = xTaskGetCurrentTaskHandle();
    ESP_LOGI(TAG, "pkt_fwd task starting (stack=%u)", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    int rc = lora_pkt_fwd_main();
    ESP_LOGW(TAG, "pkt_fwd main returned %d -- task exiting", rc);
    s_task = NULL;
    if (s_exit_sem) xSemaphoreGive(s_exit_sem);
    vTaskDelete(NULL);
}

esp_err_t pkt_fwd_start(void) {
    if (s_task != NULL) {
        ESP_LOGW(TAG, "already running");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_exit_sem == NULL) {
        s_exit_sem = xSemaphoreCreateBinary();
        if (s_exit_sem == NULL) return ESP_ERR_NO_MEM;
    } else {
        /* Drain any stale give from a previous lifecycle. */
        xSemaphoreTake(s_exit_sem, 0);
    }
    exit_sig = false;
    quit_sig = false;

    /* 把"上次 ACK"基准设为启动时刻：fault_alarm 据此得到一段约等于
     * LORA_ACK_TIMEOUT 的开机宽限，避免刚启动还没收到第一个 ACK 就误报。
     * 重启 pkt_fwd 时也会重设，避免沿用上次运行的陈旧时刻。 */
    lora_pkt_fwd_set_ack_clock(esp_timer_get_time());

    /* Supervisor task; its stack only needs to hold the lora_pkt_fwd_main frame
     * (a few kilobytes of local JSON/socket variables). The pthread workers it
     * spawns get their own 12 KB stacks via esp_pthread_set_cfg() inside
     * lora_pkt_fwd_main. */
    BaseType_t ok = xTaskCreatePinnedToCore(pkt_fwd_task, "pkt_fwd", 16 * 1024,
                                            NULL, 5, &s_task, tskNO_AFFINITY);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreate failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t pkt_fwd_stop(void) {
    ESP_LOGI(TAG, "stop requested");
    exit_sig = true;
    return ESP_OK;
}

bool pkt_fwd_is_running(void) {
    return (s_task != NULL);
}

int64_t pkt_fwd_last_ack_age_ms(void) {
    if (s_task == NULL) return INT64_MAX;
    return (esp_timer_get_time() - lora_pkt_fwd_last_ack_us()) / 1000;
}

esp_err_t pkt_fwd_wait_stopped(uint32_t timeout_ms) {
    if (s_task == NULL) return ESP_OK;
    if (s_exit_sem == NULL) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_exit_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    /* Put the give back in a non-pending state so the next start() can drain. */
    return (s_task == NULL) ? ESP_OK : ESP_ERR_TIMEOUT;
}

/* Set once at startup before the pkt_fwd task spawns, so a plain pointer read
 * from the worker threads needs no locking. NULL = console-only (upstream behaviour). */
static pkt_fwd_log_sink_t s_log_sink = NULL;

void pkt_fwd_set_log_sink(pkt_fwd_log_sink_t sink) {
    s_log_sink = sink;
}

int pkt_fwd_log_printf(const char *fmt, ...) {
    /* Per-call stack buffer keeps this reentrant across the up/down/jit worker
     * threads. Their stacks are 12 KB (see esp_pthread_set_cfg in lora_pkt_fwd.c),
     * so 256 B is safe. Note: printf/MSG are NOT redefined in this file (it does
     * not include trace.h), so fputs/vsnprintf below hit real libc -- no recursion. */
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (len <= 0) return len;

    fputs(buf, stdout);                 /* console (UART), as upstream did */
    pkt_fwd_log_sink_t sink = s_log_sink;
    if (sink) sink(buf);                /* mirror to the system log / web console */
    return len;
}
