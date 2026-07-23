#include "station_status.h"
#include "basicstation.h"   /* 公开 getter 原型，确保签名一致 */
#include "sys.h"            /* SYSIS_TC_CONNECTED / SYSIS_TC_DISCONNECTED */
#include <stdint.h>
#include "esp_timer.h"

/* 单写者（station 任务：sys_inState 在 aio_loop 任务里跑、set_running 进 aio_loop 前同任务），
 * 多读者（fault_alarm 任务 / httpd）。volatile + 32 位对齐读写在 Xtensa 上原子，无需锁。 */
static volatile bool     s_started       = false;  /* aio_loop 已进入 */
static volatile bool     s_tc_connected  = false;  /* 当前 LNS 已连 */
static volatile uint32_t s_since_disc_ms = 0;      /* 断开/启动起算时间戳(ms) */

static inline uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

void station_status_set_running(bool running) {
    s_started = running;
    if (running) {
        s_tc_connected  = false;
        s_since_disc_ms = now_ms();      /* 已启动但未连，age 自此累积 */
    }
}

void station_status_on_instate(int state) {
    switch (state) {
    case SYSIS_TC_CONNECTED:
        s_tc_connected = true;
        break;
    case SYSIS_TC_DISCONNECTED:
        if (s_tc_connected) {            /* 仅 true→false 跳变刷新时间戳 */
            s_tc_connected  = false;
            s_since_disc_ms = now_ms();
        }
        break;
    default:                            /* CUPS/DEAD 等忽略 */
        break;
    }
}

bool basicstation_is_running(void)   { return s_started; }
bool basicstation_tc_connected(void) { return s_tc_connected; }

/* 注：此处先读 s_tc_connected 再读 s_since_disc_ms，两变量读非原子。
 * 最坏在写者 disconnect 的两条赋值之间插入，会多算一个旧 age；
 * 消费方为秒级容差（/api/status 显示、fault_alarm 阈值），可容忍，下次采样自愈。 */
uint32_t basicstation_tc_disconnected_ms(void) {
    if (s_tc_connected) return 0;
    return now_ms() - s_since_disc_ms;
}
