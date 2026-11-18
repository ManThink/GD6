#pragma once

#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Launch the Semtech packet forwarder in its own FreeRTOS task.
 *
 * Preconditions (caller must ensure):
 *   - Network is up (IP acquired)
 *   - SPIFFS is mounted at /spiffs with global_conf.json (+ optional local_conf.json)
 *   - SX1302 hardware reset has already been performed
 *
 * Returns ESP_OK once the supervisor task has been created. The actual packet
 * forwarder main runs asynchronously; any fatal error aborts only its tasks
 * and sets the exit flag.
 */
esp_err_t pkt_fwd_start(void);

/**
 * Request a clean shutdown. Sets the internal exit flag; worker threads exit
 * their loops at the next wait_ms() boundary.
 */
esp_err_t pkt_fwd_stop(void);

/** True while the packet forwarder task is running. */
bool pkt_fwd_is_running(void);

/**
 * 距上次收到 LoRa 服务器 ACK（PUSH_ACK 或 PULL_ACK）的毫秒数。
 * pkt_fwd 未运行时返回 INT64_MAX（视为"无穷久没 ACK"）。
 * 启动时基准设为启动时刻，故启动后自带一段约等于 ACK 超时阈值的宽限。
 * 线程安全。
 */
int64_t pkt_fwd_last_ack_age_ms(void);

/**
 * Block until the packet forwarder task has fully exited, or until timeout_ms
 * elapses. Caller is responsible for triggering shutdown via pkt_fwd_stop().
 * Returns ESP_OK on clean exit, ESP_ERR_TIMEOUT otherwise.
 */
esp_err_t pkt_fwd_wait_stopped(uint32_t timeout_ms);

/**
 * 同步接收转发器的格式字符串和参数副本，不限制正文长度。
 * 回调须在返回前消费参数，不得长时间阻塞或调用 printf/MSG。
 */
typedef void (*pkt_fwd_log_sink_t)(const char *fmt, va_list args);

/** Register (or clear, with NULL) the sink that mirrors pktfwd output to the
 *  app (e.g. the in-RAM system log feeding the web console). */
void pkt_fwd_set_log_sink(pkt_fwd_log_sink_t sink);

/**
 * 替代上游 printf/MSG（见 trace.h）。串口完整输出原始格式化内容，
 * 再将完整参数副本交给已注册的回调。返回串口写入字符数，输出失败返回负数。
 */
int pkt_fwd_log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#ifdef __cplusplus
}
#endif
