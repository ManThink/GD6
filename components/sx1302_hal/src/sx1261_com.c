/* ESP32-S3 stub: SX1261 COM wrapper; SX1261 is not present. */
#include <stdint.h>
#include "loragw_com.h"
#include "sx1261_com.h"

int sx1261_com_open(lgw_com_type_t com_type, const char *com_path) {
    (void)com_type; (void)com_path;
    return -1;
}
int sx1261_com_close(void) { return 0; }
int sx1261_com_w(sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)op_code; (void)data; (void)size;
    return -1;
}
int sx1261_com_r(sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)op_code; (void)data; (void)size;
    return -1;
}
int sx1261_com_set_write_mode(lgw_com_write_mode_t write_mode) {
    (void)write_mode;
    return 0;
}
int sx1261_com_flush(void) { return 0; }
