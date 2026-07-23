/* ESP32-S3 stub: SX1250 USB COM path unavailable. */
#include <stdint.h>
#include "sx1250_usb.h"

int sx1250_usb_w(void *com_target, uint8_t spi_mux_target, sx1250_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)com_target; (void)spi_mux_target; (void)op_code; (void)data; (void)size;
    return -1;
}
int sx1250_usb_r(void *com_target, uint8_t spi_mux_target, sx1250_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)com_target; (void)spi_mux_target; (void)op_code; (void)data; (void)size;
    return -1;
}
