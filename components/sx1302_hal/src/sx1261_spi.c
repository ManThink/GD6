/* ESP32-S3 stub: SX1261 SPI driver; SX1261 is not wired on this port. */
#include <stdint.h>
#include "sx1261_defs.h"
#include "sx1261_spi.h"

int sx1261_spi_w(void *com_target, sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)com_target; (void)op_code; (void)data; (void)size;
    return -1;
}
int sx1261_spi_r(void *com_target, sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)com_target; (void)op_code; (void)data; (void)size;
    return -1;
}
