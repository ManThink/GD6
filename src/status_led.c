#include "status_led.h"

#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "status_led";

#define STATUS_LED_GPIO              9
#define STATUS_LED_ACTIVE_HIGH       1
#define STATUS_LED_HEARTBEAT_ON_MS   1000   /* 慢闪：亮 1 s */
#define STATUS_LED_HEARTBEAT_OFF_MS  1000   /* 慢闪：灭 1 s */

/* TPL5010 DONE 接 GPIO39：空闲高电平，保持低电平 50us 后拉高，以上升沿喂狗。
 * 状态灯每次点亮顺带踢一次；整机死锁时心跳停 → 无人喂狗 →
 * 看门狗超时(≥8s)复位整机。 */
#define WATCHDOG_GPIO            39
#define WATCHDOG_IDLE_LEVEL      1     /* 空闲高电平 */
#define WATCHDOG_KICK_PULSE_US   50    /* 踢狗脉冲宽度（拉低维持时间） */

typedef enum { LED_MODE_HEARTBEAT, LED_MODE_MANUAL } led_mode_t;

static esp_timer_handle_t s_hb_timer;
static volatile led_mode_t s_mode = LED_MODE_HEARTBEAT;
static volatile bool       s_hb_on = false;

/* 踢一次外部看门狗：拉低 -> 维持脉冲 -> 拉回高（低到高上升沿喂狗）。 */
static inline void watchdog_kick(void)
{
    gpio_set_level(WATCHDOG_GPIO, !WATCHDOG_IDLE_LEVEL);  /* 拉低 */
    esp_rom_delay_us(WATCHDOG_KICK_PULSE_US);
    gpio_set_level(WATCHDOG_GPIO, WATCHDOG_IDLE_LEVEL);   /* 拉回高 */
}

static inline void led_drive(bool on)
{
    int level = STATUS_LED_ACTIVE_HIGH ? (on ? 1 : 0) : (on ? 0 : 1);
    gpio_set_level(STATUS_LED_GPIO, level);
    if (on) watchdog_kick();   /* 点亮即喂狗 */
}

/* 一次性定时器回调：翻转 LED，再按新电平交替重装 ON/OFF 时长。 */
static void hb_timer_cb(void *arg)
{
    (void)arg;
    if (s_mode != LED_MODE_HEARTBEAT) return;   /* 已被 solid/blink 接管 */
    s_hb_on = !s_hb_on;
    led_drive(s_hb_on);
    /* 重装前再查一次 mode：若 solid/blink 在本回调执行期间抢占了 LED，
     * 就不再重装，收窄"停表后又被回调重新装载"的竞态窗口。 */
    if (s_mode != LED_MODE_HEARTBEAT) return;
    uint64_t next_ms = s_hb_on ? STATUS_LED_HEARTBEAT_ON_MS : STATUS_LED_HEARTBEAT_OFF_MS;
    esp_timer_start_once(s_hb_timer, next_ms * 1000);
}

esp_err_t status_led_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << STATUS_LED_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) { ESP_LOGE(TAG, "gpio_config: %s", esp_err_to_name(err)); return err; }
    led_drive(false);

    /* 配置 GPIO39 看门狗踢狗脚：输出、置空闲电平、开机先喂一次。 */
    gpio_config_t wd_io = {
        .pin_bit_mask = 1ULL << WATCHDOG_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&wd_io);
    if (err != ESP_OK) { ESP_LOGE(TAG, "watchdog gpio_config: %s", esp_err_to_name(err)); return err; }
    gpio_set_level(WATCHDOG_GPIO, WATCHDOG_IDLE_LEVEL);
    watchdog_kick();

    const esp_timer_create_args_t targs = {
        .callback = hb_timer_cb,
        .name     = "status_led_hb",
    };
    err = esp_timer_create(&targs, &s_hb_timer);
    if (err != ESP_OK) { ESP_LOGE(TAG, "esp_timer_create: %s", esp_err_to_name(err)); return err; }

    /* 立即进入心跳：点亮并装 ON 时长 */
    s_mode  = LED_MODE_HEARTBEAT;
    s_hb_on = true;
    led_drive(true);
    err = esp_timer_start_once(s_hb_timer, (uint64_t)STATUS_LED_HEARTBEAT_ON_MS * 1000);
    if (err != ESP_OK) { ESP_LOGE(TAG, "esp_timer_start: %s", esp_err_to_name(err)); return err; }

    ESP_LOGI(TAG, "status LED on GPIO%d, heartbeat %d/%d ms",
             STATUS_LED_GPIO, STATUS_LED_HEARTBEAT_ON_MS, STATUS_LED_HEARTBEAT_OFF_MS);
    ESP_LOGI(TAG, "watchdog kick on GPIO%d (idle=%d, pulse=%dus), fed on each LED-on",
             WATCHDOG_GPIO, WATCHDOG_IDLE_LEVEL, WATCHDOG_KICK_PULSE_US);
    return ESP_OK;
}

void status_led_solid(bool on)
{
    s_mode = LED_MODE_MANUAL;          /* 先切模式，回调下次进入即早退 */
    esp_timer_stop(s_hb_timer);        /* 未运行返回 INVALID_STATE，忽略 */
    led_drive(on);
}

void status_led_blink(int times, int on_ms, int off_ms)
{
    s_mode = LED_MODE_MANUAL;
    esp_timer_stop(s_hb_timer);
    for (int i = 0; i < times; i++) {
        led_drive(true);
        vTaskDelay(pdMS_TO_TICKS(on_ms));
        led_drive(false);
        vTaskDelay(pdMS_TO_TICKS(off_ms));
    }
}

void status_led_heartbeat(void)
{
    s_mode  = LED_MODE_HEARTBEAT;
    s_hb_on = true;
    led_drive(true);
    esp_timer_stop(s_hb_timer);   /* 若定时器已运行则先停，忽略 INVALID_STATE */
    esp_timer_start_once(s_hb_timer, (uint64_t)STATUS_LED_HEARTBEAT_ON_MS * 1000);
}
