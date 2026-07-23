/* ESP32-S3 stub: Listen-Before-Talk requires SX1261 which is absent on this
 * port. lgw_lbt_tx_status() reports 'allowed' so TX requests proceed; TX
 * start/stop are no-ops returning success. */
#include <stdbool.h>
#include <stdint.h>
#include "loragw_hal.h"
#include "loragw_lbt.h"

int lgw_lbt_start(const struct lgw_conf_sx1261_s *sx1261_context, const struct lgw_pkt_tx_s *pkt) {
    (void)sx1261_context; (void)pkt;
    return 0;
}

int lgw_lbt_stop(void) {
    return 0;
}

int lgw_lbt_tx_status(uint8_t rf_chain, bool *tx_ok) {
    (void)rf_chain;
    if (tx_ok) *tx_ok = true;
    return 0;
}
