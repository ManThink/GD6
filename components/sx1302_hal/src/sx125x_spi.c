/*
 * ESP32-S3 port of sx1302_hal sx125x_spi.c.
 * Original: (C)2019 Semtech, Revised BSD License.
 * SX125x radios sit behind the SX1302 internal mux (shared SPI bus). We reuse
 * the single-byte helpers from loragw_spi.c instead of Linux spidev ioctls.
 */

#include <stdint.h>
#include <stddef.h>
#include "loragw_spi.h"
#include "sx125x_spi.h"

#define SX125x_WRITE_ACCESS 0x80

int sx125x_spi_w(void *com_target, uint8_t spi_mux_target, uint8_t address, uint8_t data) {
    if (com_target == NULL) return LGW_SPI_ERROR;
    return lgw_spi_w(com_target, spi_mux_target, (uint16_t)(address | SX125x_WRITE_ACCESS), data);
}

int sx125x_spi_r(void *com_target, uint8_t spi_mux_target, uint8_t address, uint8_t *data) {
    if (com_target == NULL || data == NULL) return LGW_SPI_ERROR;
    return lgw_spi_r(com_target, spi_mux_target, (uint16_t)(address & 0x7F), data);
}
