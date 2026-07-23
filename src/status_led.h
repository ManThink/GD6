#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <stdbool.h>
#include "esp_err.h"

/* GPIO9 状态灯。
 * status_led_init() 后即开始慢闪心跳（代表固件正常运行）。
 * solid/blink 会临时停掉心跳并接管 LED；恢复出厂等路径会随后重启，
 * 非重启路径可调用 status_led_heartbeat() 恢复心跳。 */
esp_err_t status_led_init(void);

/* 停心跳，常亮 (on=true) / 常灭 (on=false)。 */
void status_led_solid(bool on);

/* 停心跳，阻塞快闪 times 次（每次亮 on_ms、灭 off_ms），结束保持灭。
 * 调用方通常是即将重启的任务，故允许阻塞。 */
void status_led_blink(int times, int on_ms, int off_ms);

/* 恢复慢闪心跳（撤销 solid/blink 的接管）。用于不重启的临时动作之后。 */
void status_led_heartbeat(void);

#endif /* STATUS_LED_H */
