/*
 * ESP32-S3 port of sx1302_hal libloragw/src/loragw_com.c
 * Original: (C)2020 Semtech, Revised BSD License.
 * Change summary: USB path removed (ESP32-S3 cannot impersonate the CoreCell
 * STM32 bridge). Only LGW_COM_SPI is supported at runtime; requests for
 * LGW_COM_USB return LGW_COM_ERROR.
 */

#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"

#include "loragw_com.h"
#include "loragw_spi.h"
#include "loragw_aux.h"

static const char *TAG = "loragw_com";

#define CHECK_NULL(a) do { if ((a) == NULL) { ESP_LOGE(TAG, "NULL pointer"); return LGW_COM_ERROR; } } while (0)

static lgw_com_type_t _lgw_com_type   = LGW_COM_UNKNOWN;
static void          *_lgw_com_target = NULL;

int lgw_com_open(lgw_com_type_t com_type, const char * com_path) {
    int com_stat;

    if (com_type == LGW_COM_USB) {
        ESP_LOGE(TAG, "USB COM type not supported on ESP32 port");
        return LGW_COM_ERROR;
    }
    if (com_type != LGW_COM_SPI) {
        ESP_LOGE(TAG, "unknown COM type %d", (int)com_type);
        return LGW_COM_ERROR;
    }

    if (_lgw_com_target != NULL) {
        ESP_LOGW(TAG, "concentrator already connected; closing first");
        lgw_com_close();
    }

    _lgw_com_type = com_type;
    com_stat = lgw_spi_open(com_path, &_lgw_com_target);
    return com_stat;
}

int lgw_com_close(void) {
    int com_stat;

    if (_lgw_com_target == NULL) {
        ESP_LOGE(TAG, "concentrator is not connected");
        return -1;
    }

    com_stat = lgw_spi_close(_lgw_com_target);
    _lgw_com_target = NULL;
    _lgw_com_type   = LGW_COM_UNKNOWN;
    return com_stat;
}

int lgw_com_w(uint8_t spi_mux_target, uint16_t address, uint8_t data) {
    CHECK_NULL(_lgw_com_target);
    return lgw_spi_w(_lgw_com_target, spi_mux_target, address, data);
}

int lgw_com_r(uint8_t spi_mux_target, uint16_t address, uint8_t *data) {
    CHECK_NULL(_lgw_com_target);
    CHECK_NULL(data);
    return lgw_spi_r(_lgw_com_target, spi_mux_target, address, data);
}

int lgw_com_rmw(uint8_t spi_mux_target, uint16_t address, uint8_t offs, uint8_t leng, uint8_t data) {
    CHECK_NULL(_lgw_com_target);
    return lgw_spi_rmw(_lgw_com_target, spi_mux_target, address, offs, leng, data);
}

int lgw_com_wb(uint8_t spi_mux_target, uint16_t address, const uint8_t *data, uint16_t size) {
    CHECK_NULL(_lgw_com_target);
    CHECK_NULL(data);
    return lgw_spi_wb(_lgw_com_target, spi_mux_target, address, data, size);
}

int lgw_com_rb(uint8_t spi_mux_target, uint16_t address, uint8_t *data, uint16_t size) {
    CHECK_NULL(_lgw_com_target);
    CHECK_NULL(data);
    return lgw_spi_rb(_lgw_com_target, spi_mux_target, address, data, size);
}

int lgw_com_set_write_mode(lgw_com_write_mode_t write_mode) {
    (void)write_mode;
    /* Only single-write mode is supported on SPI. */
    return LGW_COM_SUCCESS;
}

int lgw_com_flush(void) {
    /* Nothing to flush on a polling SPI master. */
    return LGW_COM_SUCCESS;
}

uint16_t lgw_com_chunk_size(void) {
    if (_lgw_com_type == LGW_COM_SPI) {
        return lgw_spi_chunk_size();
    }
    return 0;
}

int lgw_com_get_temperature(float * temperature) {
    (void)temperature;
    ESP_LOGE(TAG, "temperature read not supported on SPI port");
    return -1;
}

void* lgw_com_target(void) {
    return _lgw_com_target;
}

lgw_com_type_t lgw_com_type(void) {
    return _lgw_com_type;
}
