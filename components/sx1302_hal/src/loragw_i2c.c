/* ESP32-S3 stub: Linux i2c-dev interface is not used on this target. */
#include <stdint.h>
#include "loragw_i2c.h"

int i2c_linuxdev_open(const char *path, uint8_t device_addr, int *i2c_fd) {
    (void)path; (void)device_addr;
    if (i2c_fd) *i2c_fd = -1;
    return LGW_I2C_ERROR;
}
int i2c_linuxdev_close(int i2c_fd) { (void)i2c_fd; return LGW_I2C_ERROR; }
int i2c_linuxdev_read(int i2c_fd, uint8_t device_addr, uint8_t reg_addr, uint8_t *data) {
    (void)i2c_fd; (void)device_addr; (void)reg_addr;
    if (data) *data = 0;
    return LGW_I2C_ERROR;
}
int i2c_linuxdev_write(int i2c_fd, uint8_t device_addr, uint8_t reg_addr, uint8_t data) {
    (void)i2c_fd; (void)device_addr; (void)reg_addr; (void)data;
    return LGW_I2C_ERROR;
}
int i2c_linuxdev_write_buffer(int i2c_fd, uint8_t device_addr, uint8_t *buffer, uint8_t size) {
    (void)i2c_fd; (void)device_addr; (void)buffer; (void)size;
    return LGW_I2C_ERROR;
}
