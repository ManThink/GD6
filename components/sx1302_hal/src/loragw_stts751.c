/* ESP32-S3 stub: STTS751 I2C temperature sensor is not wired in this port. */
#include <stdint.h>
#include "loragw_i2c.h"
#include "loragw_stts751.h"

int stts751_configure(int i2c_fd, uint8_t i2c_addr) {
    (void)i2c_fd; (void)i2c_addr;
    return LGW_I2C_ERROR;
}
int stts751_get_temperature(int i2c_fd, uint8_t i2c_addr, float *temperature) {
    (void)i2c_fd; (void)i2c_addr;
    if (temperature) *temperature = 25.0f;
    return LGW_I2C_ERROR;
}
