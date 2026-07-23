#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exercise the SX1302 SPI path end-to-end: drive the RESET pin, open the
 * com layer, read the version register. Returns ESP_OK if we got a sane
 * chip version byte back. */
esp_err_t sx1302_selftest(void);

#ifdef __cplusplus
}
#endif
