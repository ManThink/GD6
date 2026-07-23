/*
 * ESP32-S3 port of sx1302_hal libloragw/src/loragw_spi.c
 * Original: (C)2019 Semtech, Revised BSD License.
 *
 * Replaces the Linux spidev interface with ESP-IDF spi_master. The SPI bus
 * is configured once in lgw_spi_open() and released in lgw_spi_close().
 *
 * SX1302 SPI frame layout (HAL-level):
 *   TX : [ mux_target ][ rw | addrH ][ addrL ][ wdata | 00 ][ 00 ]...
 *   RX : for reads, the payload byte is clocked out during the last transfer slot.
 * The chip uses SPI mode 0, MSB first, up to 20 MHz on the bus in practice;
 * we default to 8 MHz to match the reference design.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "sdkconfig.h"

#include "loragw_spi.h"
#include "loragw_aux.h"

static const char *TAG = "loragw_spi";

#define READ_ACCESS     0x00
#define WRITE_ACCESS    0x80
#define LGW_BURST_CHUNK 1024

#ifndef CONFIG_SX1302_SPI_HOST
#define CONFIG_SX1302_SPI_HOST   3
#endif
#ifndef CONFIG_SX1302_PIN_SCLK
#define CONFIG_SX1302_PIN_SCLK   4
#endif
#ifndef CONFIG_SX1302_PIN_MOSI
#define CONFIG_SX1302_PIN_MOSI   5
#endif
#ifndef CONFIG_SX1302_PIN_MISO
#define CONFIG_SX1302_PIN_MISO   6
#endif
#ifndef CONFIG_SX1302_PIN_CS
#define CONFIG_SX1302_PIN_CS     7
#endif
#ifndef CONFIG_SX1302_SPI_FREQ_HZ
#define CONFIG_SX1302_SPI_FREQ_HZ 8000000
#endif

#define CHECK_NULL(a) do { if ((a) == NULL) { ESP_LOGE(TAG, "NULL pointer"); return LGW_SPI_ERROR; } } while (0)

typedef struct {
    spi_host_device_t   host;
    spi_device_handle_t dev;
} lgw_spi_ctx_t;

static bool s_bus_installed = false;

int lgw_spi_open(const char * com_path, void **com_target_ptr) {
    (void)com_path;   /* ESP-IDF ignores the Linux device path. */
    CHECK_NULL(com_target_ptr);

    lgw_spi_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx == NULL) {
        ESP_LOGE(TAG, "calloc failed");
        return LGW_SPI_ERROR;
    }

    ctx->host = (CONFIG_SX1302_SPI_HOST == 2) ? SPI2_HOST : SPI3_HOST;

    if (!s_bus_installed) {
        spi_bus_config_t bus = {
            .mosi_io_num     = CONFIG_SX1302_PIN_MOSI,
            .miso_io_num     = CONFIG_SX1302_PIN_MISO,
            .sclk_io_num     = CONFIG_SX1302_PIN_SCLK,
            .quadwp_io_num   = -1,
            .quadhd_io_num   = -1,
            .max_transfer_sz = 4096,
        };
        esp_err_t err = spi_bus_initialize(ctx->host, &bus, SPI_DMA_CH_AUTO);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "spi_bus_initialize: %s", esp_err_to_name(err));
            free(ctx);
            return LGW_SPI_ERROR;
        }
        s_bus_installed = true;
    }

    spi_device_interface_config_t devcfg = {
        .command_bits     = 0,
        .address_bits     = 0,
        .mode             = 0,
        .clock_speed_hz   = CONFIG_SX1302_SPI_FREQ_HZ,
        .spics_io_num     = CONFIG_SX1302_PIN_CS,
        .queue_size       = 4,
        .flags            = 0,
    };
    esp_err_t err = spi_bus_add_device(ctx->host, &devcfg, &ctx->dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device: %s", esp_err_to_name(err));
        free(ctx);
        return LGW_SPI_ERROR;
    }

    *com_target_ptr = ctx;
    ESP_LOGI(TAG, "SX1302 SPI opened host=SPI%d cs=%d freq=%d Hz",
             (ctx->host == SPI2_HOST) ? 2 : 3,
             CONFIG_SX1302_PIN_CS,
             CONFIG_SX1302_SPI_FREQ_HZ);
    return LGW_SPI_SUCCESS;
}

int lgw_spi_close(void *com_target) {
    CHECK_NULL(com_target);
    lgw_spi_ctx_t *ctx = (lgw_spi_ctx_t *)com_target;
    spi_bus_remove_device(ctx->dev);
    spi_bus_free(ctx->host);
    s_bus_installed = false;
    free(ctx);
    return LGW_SPI_SUCCESS;
}

static int spi_xfer(lgw_spi_ctx_t *ctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    spi_transaction_t t = {0};
    t.length    = len * 8;
    t.tx_buffer = tx;
    t.rx_buffer = rx;
    esp_err_t err = spi_device_polling_transmit(ctx->dev, &t);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi xfer: %s", esp_err_to_name(err));
        return LGW_SPI_ERROR;
    }
    return LGW_SPI_SUCCESS;
}

int lgw_spi_w(void *com_target, uint8_t spi_mux_target, uint16_t address, uint8_t data) {
    CHECK_NULL(com_target);
    uint8_t out_buf[4];
    out_buf[0] = spi_mux_target;
    out_buf[1] = WRITE_ACCESS | ((address >> 8) & 0x7F);
    out_buf[2] =                ((address >> 0) & 0xFF);
    out_buf[3] = data;
    return spi_xfer((lgw_spi_ctx_t *)com_target, out_buf, NULL, 4);
}

int lgw_spi_r(void *com_target, uint8_t spi_mux_target, uint16_t address, uint8_t *data) {
    CHECK_NULL(com_target);
    CHECK_NULL(data);
    uint8_t out_buf[5] = {0};
    uint8_t in_buf[5]  = {0};
    out_buf[0] = spi_mux_target;
    out_buf[1] = READ_ACCESS | ((address >> 8) & 0x7F);
    out_buf[2] =               ((address >> 0) & 0xFF);
    int ret = spi_xfer((lgw_spi_ctx_t *)com_target, out_buf, in_buf, 5);
    if (ret == LGW_SPI_SUCCESS) {
        *data = in_buf[4];
    }
    return ret;
}

int lgw_spi_rmw(void *com_target, uint8_t spi_mux_target, uint16_t address, uint8_t offs, uint8_t leng, uint8_t data) {
    uint8_t cur = 0;
    int st = lgw_spi_r(com_target, spi_mux_target, address, &cur);
    if (st != LGW_SPI_SUCCESS) return st;
    uint8_t mask  = ((1u << leng) - 1u) << offs;
    uint8_t shift = (uint8_t)(data << offs);
    uint8_t newv  = (cur & ~mask) | (shift & mask);
    return lgw_spi_w(com_target, spi_mux_target, address, newv);
}

int lgw_spi_wb(void *com_target, uint8_t spi_mux_target, uint16_t address, const uint8_t *data, uint16_t size) {
    CHECK_NULL(com_target);
    CHECK_NULL(data);
    if (size == 0) return LGW_SPI_ERROR;

    lgw_spi_ctx_t *ctx = (lgw_spi_ctx_t *)com_target;
    uint16_t remaining = size;
    uint16_t offset = 0;

    while (remaining > 0) {
        uint16_t chunk = (remaining < LGW_BURST_CHUNK) ? remaining : LGW_BURST_CHUNK;
        uint8_t *tx = malloc(3 + chunk);
        if (tx == NULL) return LGW_SPI_ERROR;
        tx[0] = spi_mux_target;
        tx[1] = WRITE_ACCESS | ((address >> 8) & 0x7F);
        tx[2] =                ((address >> 0) & 0xFF);
        memcpy(tx + 3, data + offset, chunk);
        int st = spi_xfer(ctx, tx, NULL, 3 + chunk);
        free(tx);
        if (st != LGW_SPI_SUCCESS) return st;
        offset    += chunk;
        remaining -= chunk;
    }
    return LGW_SPI_SUCCESS;
}

int lgw_spi_rb(void *com_target, uint8_t spi_mux_target, uint16_t address, uint8_t *data, uint16_t size) {
    CHECK_NULL(com_target);
    CHECK_NULL(data);
    if (size == 0) return LGW_SPI_ERROR;

    lgw_spi_ctx_t *ctx = (lgw_spi_ctx_t *)com_target;
    uint16_t remaining = size;
    uint16_t offset = 0;

    while (remaining > 0) {
        uint16_t chunk = (remaining < LGW_BURST_CHUNK) ? remaining : LGW_BURST_CHUNK;
        uint8_t *tx = calloc(1, 4 + chunk);
        uint8_t *rx = calloc(1, 4 + chunk);
        if (tx == NULL || rx == NULL) { free(tx); free(rx); return LGW_SPI_ERROR; }
        tx[0] = spi_mux_target;
        tx[1] = READ_ACCESS | ((address >> 8) & 0x7F);
        tx[2] =               ((address >> 0) & 0xFF);
        tx[3] = 0x00;
        int st = spi_xfer(ctx, tx, rx, 4 + chunk);
        if (st == LGW_SPI_SUCCESS) {
            memcpy(data + offset, rx + 4, chunk);
        }
        free(tx); free(rx);
        if (st != LGW_SPI_SUCCESS) return st;
        offset    += chunk;
        remaining -= chunk;
    }
    return LGW_SPI_SUCCESS;
}

uint16_t lgw_spi_chunk_size(void) {
    return (uint16_t)LGW_BURST_CHUNK;
}

int lgw_spi_raw_xfer(void *com_target, const uint8_t *tx, uint8_t *rx, uint16_t len) {
    CHECK_NULL(com_target);
    CHECK_NULL(tx);
    if (len == 0) return LGW_SPI_ERROR;
    return spi_xfer((lgw_spi_ctx_t *)com_target, tx, rx, len);
}
