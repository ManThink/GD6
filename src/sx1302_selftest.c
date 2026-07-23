#include "sx1302_selftest.h"

#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "sdkconfig.h"

#include "loragw_reg.h"
#include "loragw_com.h"

static const char *TAG = "sx1302_selftest";

#ifndef CONFIG_SX1302_PIN_RESET
#define CONFIG_SX1302_PIN_RESET   15
#endif
#ifndef CONFIG_SX1302_PIN_POWER_EN
#define CONFIG_SX1302_PIN_POWER_EN 16
#endif

static void sx1302_hw_reset(void) {
    if (CONFIG_SX1302_PIN_POWER_EN >= 0) {
        gpio_config_t en = {
            .pin_bit_mask = 1ULL << CONFIG_SX1302_PIN_POWER_EN,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&en);
        gpio_set_level(CONFIG_SX1302_PIN_POWER_EN, 1);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (CONFIG_SX1302_PIN_RESET >= 0) {
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << CONFIG_SX1302_PIN_RESET,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&io);
        gpio_set_level(CONFIG_SX1302_PIN_RESET, 1);
        vTaskDelay(pdMS_TO_TICKS(5));
        gpio_set_level(CONFIG_SX1302_PIN_RESET, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* Expected SX1302 silicon version (COMMON_VERSION register). lgw_connect()
 * only verifies that the SPI read returned without a bus error, so on a
 * disconnected bus MISO floats to 0x00 or is pulled to 0xFF and the HAL
 * reports success. We re-read here and validate the value to actually
 * detect a missing / unpowered / miswired concentrator. */
#define SX1302_CHIP_VERSION_EXPECTED 0x10

esp_err_t sx1302_selftest(void) {
    ESP_LOGI(TAG, "SX1302 hardware reset (RST=%d, POWER_EN=%d)",
             CONFIG_SX1302_PIN_RESET, CONFIG_SX1302_PIN_POWER_EN);
    sx1302_hw_reset();

    /* com_path is ignored by our ESP-IDF SPI backend, but the HAL still
     * requires a non-NULL string to pass its internal argument check. */
    int rc = lgw_connect(LGW_COM_SPI, "spi3");
    if (rc != 0) {
        ESP_LOGE(TAG, "lgw_connect failed (%d). Check SPI wiring, 3.3V supply, and RESET timing.", rc);
        return ESP_FAIL;
    }

    /* Validate the chip is really answering. A floating MISO reads 0x00 or
     * 0xFF on every transaction; a live SX1302 answers 0x10. */
    int32_t ver = 0;
    if (lgw_reg_r(SX1302_REG_COMMON_VERSION_VERSION, &ver) != 0) {
        ESP_LOGE(TAG, "failed to read chip version register");
        lgw_disconnect();
        return ESP_FAIL;
    }
    uint8_t v = (uint8_t)(ver & 0xFF);
    if (v == 0x00 || v == 0xFF) {
        ESP_LOGE(TAG, "chip version reads 0x%02X -- SPI bus appears idle/floating. "
                      "Check SX1302 power, RESET timing, and MISO/MOSI/SCK/CS wiring.", v);
        lgw_disconnect();
        return ESP_FAIL;
    }
    if (v != SX1302_CHIP_VERSION_EXPECTED) {
        ESP_LOGW(TAG, "chip version 0x%02X differs from expected 0x%02X -- proceeding anyway",
                 v, SX1302_CHIP_VERSION_EXPECTED);
    } else {
        ESP_LOGI(TAG, "SX1302 chip version 0x%02X confirmed", v);
    }

    lgw_disconnect();
    return ESP_OK;
}
