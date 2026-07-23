/*
 * ESP32-S3 port of sx1302_hal sx1250_spi.c.
 * Original: (C)2019 Semtech, Revised BSD License.
 *
 * SX1250 radios sit behind the SX1302 concentrator's internal mux. The on-wire
 * frame layout when addressing a radio is *not* the SX1302 register protocol —
 * there is no WRITE_ACCESS bit and no 16-bit address. The SX1302 forwards the
 * bytes after the leading mux byte verbatim to the SX1250's NSS:
 *
 *     [ spi_mux_target ][ op_code ][ payload / NOP ... ]
 *
 * For reads, the SX1250 clocks its response back during the NOP slots within
 * the *same* CS-low cycle, so we must do a single full-duplex transaction
 * rather than a write-then-read pair.
 */

#include <stdint.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

#include "loragw_spi.h"
#include "loragw_aux.h"
#include "sx1250_defs.h"
#include "sx1250_spi.h"

#define WAIT_BUSY_SX1250_MS  1
#define SX1250_HEADER_LEN    2   /* spi_mux_target + op_code */

int sx1250_spi_w(void *com_target, uint8_t spi_mux_target, sx1250_op_code_t op_code,
                 uint8_t *data, uint16_t size) {
    if (com_target == NULL || data == NULL) return LGW_SPI_ERROR;
    wait_ms(WAIT_BUSY_SX1250_MS);

    uint16_t frame_len = (uint16_t)(SX1250_HEADER_LEN + size);
    uint8_t *tx = malloc(frame_len);
    if (tx == NULL) return LGW_SPI_ERROR;

    tx[0] = spi_mux_target;
    tx[1] = (uint8_t)op_code;
    memcpy(tx + SX1250_HEADER_LEN, data, size);

    int st = lgw_spi_raw_xfer(com_target, tx, NULL, frame_len);
    free(tx);
    return st;
}

int sx1250_spi_r(void *com_target, uint8_t spi_mux_target, sx1250_op_code_t op_code,
                 uint8_t *data, uint16_t size) {
    if (com_target == NULL || data == NULL) return LGW_SPI_ERROR;
    wait_ms(WAIT_BUSY_SX1250_MS);

    uint16_t frame_len = (uint16_t)(SX1250_HEADER_LEN + size);
    uint8_t *tx = calloc(1, frame_len);
    uint8_t *rx = calloc(1, frame_len);
    if (tx == NULL || rx == NULL) { free(tx); free(rx); return LGW_SPI_ERROR; }

    tx[0] = spi_mux_target;
    tx[1] = (uint8_t)op_code;
    /* tx[SX1250_HEADER_LEN ...] left at 0 (NOP) so the chip can clock its
     * response back into rx during the same CS cycle. */

    int st = lgw_spi_raw_xfer(com_target, tx, rx, frame_len);
    if (st == LGW_SPI_SUCCESS) {
        memcpy(data, rx + SX1250_HEADER_LEN, size);
    }
    free(tx); free(rx);
    return st;
}
