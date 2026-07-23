/* ESP32-S3 stub: MCU USB bridge protocol (CoreCell v3) is not supported. */
#include <stdint.h>
#include <stddef.h>
#include "loragw_mcu.h"

int mcu_ping(int fd, s_ping_info *info) {
    (void)fd; (void)info;
    return -1;
}
int mcu_boot(int fd) { (void)fd; return -1; }
int mcu_get_status(int fd, s_status *status) {
    (void)fd;
    if (status) { status->system_time_ms = 0; status->temperature = 25.0f; }
    return -1;
}
int mcu_gpio_write(int fd, uint8_t port, uint8_t pin, uint8_t value) {
    (void)fd; (void)port; (void)pin; (void)value;
    return -1;
}
int mcu_spi_write(int fd, uint8_t *in_out_buf, size_t buf_size) {
    (void)fd; (void)in_out_buf; (void)buf_size;
    return -1;
}
int mcu_spi_store(uint8_t *in_out_buf, size_t buf_size) {
    (void)in_out_buf; (void)buf_size;
    return -1;
}
int mcu_spi_flush(int fd) { (void)fd; return -1; }
