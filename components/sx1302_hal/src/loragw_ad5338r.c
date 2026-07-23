/* ESP32-S3 stub: AD5338R DAC (used on full-duplex CN490 ref) is not present. */
#include <stdint.h>
#include "loragw_i2c.h"
#include "loragw_ad5338r.h"

int ad5338r_configure(int i2c_fd, uint8_t i2c_addr) {
    (void)i2c_fd; (void)i2c_addr;
    return LGW_I2C_ERROR;
}
int ad5338r_write(int i2c_fd, uint8_t i2c_addr, uint8_t buf[static AD5338R_CMD_SIZE]) {
    (void)i2c_fd; (void)i2c_addr; (void)buf;
    return LGW_I2C_ERROR;
}
