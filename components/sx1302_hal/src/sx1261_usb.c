/* ESP32-S3 stub: SX1261 USB driver; USB bridge absent on this port. */
#include <stdint.h>
#include "loragw_com.h"
#include "sx1261_usb.h"

int sx1261_usb_w(void *com_target, sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)com_target; (void)op_code; (void)data; (void)size;
    return -1;
}
int sx1261_usb_r(void *com_target, sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)com_target; (void)op_code; (void)data; (void)size;
    return -1;
}
int sx1261_usb_set_write_mode(lgw_com_write_mode_t write_mode) {
    (void)write_mode;
    return 0;
}
int sx1261_usb_flush(void *com_target) {
    (void)com_target;
    return 0;
}
