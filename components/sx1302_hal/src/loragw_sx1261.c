/* ESP32-S3 stub: SX1261 auxiliary radio is not present on this port. */
#include <stdint.h>
#include <stdbool.h>
#include "loragw_hal.h"
#include "loragw_com.h"
#include "loragw_sx1261.h"

int sx1261_connect(lgw_com_type_t com_type, const char *com_path) {
    (void)com_type; (void)com_path;
    return -1;
}
int sx1261_disconnect(void) { return 0; }

int sx1261_reg_w(sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)op_code; (void)data; (void)size;
    return -1;
}
int sx1261_reg_r(sx1261_op_code_t op_code, uint8_t *data, uint16_t size) {
    (void)op_code; (void)data; (void)size;
    return -1;
}

int sx1261_load_pram(void) { return -1; }
int sx1261_calibrate(uint32_t freq_hz) { (void)freq_hz; return -1; }
int sx1261_setup(void) { return -1; }
int sx1261_set_rx_params(uint32_t freq_hz, uint8_t bandwidth) {
    (void)freq_hz; (void)bandwidth;
    return -1;
}

int sx1261_lbt_start(lgw_lbt_scan_time_t scan_time_us, int8_t threshold_dbm) {
    (void)scan_time_us; (void)threshold_dbm;
    return -1;
}
int sx1261_lbt_stop(void) { return -1; }

int sx1261_spectral_scan_start(uint16_t nb_scan) { (void)nb_scan; return -1; }
int sx1261_spectral_scan_status(lgw_spectral_scan_status_t *status) {
    if (status) *status = LGW_SPECTRAL_SCAN_STATUS_UNKNOWN;
    return -1;
}
int sx1261_spectral_scan_get_results(int8_t rssi_offset, int16_t *levels_dbm, uint16_t *results) {
    (void)rssi_offset; (void)levels_dbm; (void)results;
    return -1;
}
int sx1261_spectral_scan_abort(void) { return -1; }
