#include "periph_power.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "sdkconfig.h"

static const char *TAG = "periph_power";

/* 共用电源使能引脚。以 sdkconfig.defaults 的 CONFIG_PERIPH_POWER_EN_GPIO 为真源；
 * 这里的 #ifndef 仅为符号缺失时的编译兜底（默认 GPIO16）。 */
#ifndef CONFIG_PERIPH_POWER_EN_GPIO
#define CONFIG_PERIPH_POWER_EN_GPIO 16
#endif

/* 冷上电时序（与设计 spec 一致）：断电保持 / 上电稳定。 */
#define PERIPH_POWER_OFF_MS     500
#define PERIPH_POWER_SETTLE_MS  200

void periph_power_reset(void)
{
    if (CONFIG_PERIPH_POWER_EN_GPIO < 0) {
        ESP_LOGI(TAG, "shared power-enable disabled (GPIO=%d); skipping power-cycle",
                 CONFIG_PERIPH_POWER_EN_GPIO);
        return;
    }

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << CONFIG_PERIPH_POWER_EN_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);

    /* 低电平有效：先拉高断电，让 LoRa 前端与 4G 模组彻底掉电。 */
    ESP_LOGI(TAG, "peripheral power OFF (GPIO%d HIGH), hold %dms",
             CONFIG_PERIPH_POWER_EN_GPIO, PERIPH_POWER_OFF_MS);
    gpio_set_level(CONFIG_PERIPH_POWER_EN_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(PERIPH_POWER_OFF_MS));

    /* 拉低上电，等电源轨稳定后再返回（之后各芯片自身复位才跑）。 */
    ESP_LOGI(TAG, "peripheral power ON (GPIO%d LOW), settle %dms",
             CONFIG_PERIPH_POWER_EN_GPIO, PERIPH_POWER_SETTLE_MS);
    gpio_set_level(CONFIG_PERIPH_POWER_EN_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(PERIPH_POWER_SETTLE_MS));

    /* 保持 LOW（供电）返回，运行期不再改动该引脚。 */
}
