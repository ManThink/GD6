/*
 * ESP32-S3 port of sx1302_hal libloragw/src/loragw_aux.c
 * Original: (C)2019 Semtech, Revised BSD License.
 * Changes: POSIX clock_nanosleep replaced with FreeRTOS / esp_rom_delay_us.
 *          gettimeofday is available from ESP-IDF newlib, so timeout_check
 *          and _meas_time_* are kept as-is.
 */

#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_rom_sys.h"

#include "loragw_aux.h"
#include "loragw_hal.h"

#if DEBUG_AUX == 1
    #define DEBUG_MSG(str)                fprintf(stdout, str)
    #define DEBUG_PRINTF(fmt, args...)    fprintf(stdout,"%s:%d: "fmt, __FUNCTION__, __LINE__, args)
#else
    #define DEBUG_MSG(str)
    #define DEBUG_PRINTF(fmt, args...)
#endif

void wait_us(unsigned long delay_us) {
    if (delay_us == 0) {
        return;
    }
    if (delay_us < 2000UL) {
        /* Busy-wait for sub-millisecond precision. */
        esp_rom_delay_us((uint32_t)delay_us);
    } else {
        /* Coarser than the tick; yield via FreeRTOS. */
        TickType_t ticks = pdMS_TO_TICKS((delay_us + 999UL) / 1000UL);
        if (ticks == 0) {
            ticks = 1;
        }
        vTaskDelay(ticks);
    }
}

void wait_ms(unsigned long delay_ms) {
    if (delay_ms == 0) {
        return;
    }
    TickType_t ticks = pdMS_TO_TICKS(delay_ms);
    if (ticks == 0) {
        ticks = 1;
    }
    vTaskDelay(ticks);
}

uint32_t lora_packet_time_on_air(const uint8_t bw, const uint8_t sf, const uint8_t cr, const uint16_t n_symbol_preamble,
                                 const bool no_header, const bool no_crc, const uint8_t size,
                                 double * out_nb_symbols, uint32_t * out_nb_symbols_payload, uint16_t * out_t_symbol_us) {
    uint8_t H, DE, n_bit_crc;
    uint8_t bw_pow;
    uint16_t t_symbol_us;
    double n_symbol;
    uint32_t toa_us, n_symbol_payload;

    if (IS_LORA_DR(sf) == false) {
        printf("ERROR: wrong datarate - %s\n", __FUNCTION__);
        return 0;
    }
    if (IS_LORA_BW(bw) == false) {
        printf("ERROR: wrong bandwidth - %s\n", __FUNCTION__);
        return 0;
    }
    if (IS_LORA_CR(cr) == false) {
        printf("ERROR: wrong coding rate - %s\n", __FUNCTION__);
        return 0;
    }

    switch (bw) {
        case BW_125KHZ: bw_pow = 1; break;
        case BW_250KHZ: bw_pow = 2; break;
        case BW_500KHZ: bw_pow = 4; break;
        default:
            printf("ERROR: unsupported bandwith 0x%02X (%s)\n", bw, __FUNCTION__);
            return 0;
    }

    t_symbol_us = (1 << sf) * 8 / bw_pow;

    H = (no_header == false) ? 1 : 0;
    DE = (sf >= 11) ? 1 : 0;
    n_bit_crc = (no_crc == false) ? 16 : 0;

    n_symbol_payload = ceil( MAX( (double)( 8 * size + n_bit_crc - 4*sf + ((sf >= 7) ? 8 : 0) + 20*H ), 0.0) /
                                  (double)( 4 * (sf - 2*DE)) )
                       * ( cr + 4 );

    n_symbol = (double)n_symbol_preamble + ((sf >= 7) ? 4.25 : 6.25) + 8.0 + (double)n_symbol_payload;

    toa_us = (uint32_t)( (double)n_symbol * (double)t_symbol_us );

    DEBUG_PRINTF("INFO: LoRa packet ToA: %u us (n_symbol:%f, t_symbol_us:%u)\n", toa_us, n_symbol, t_symbol_us);

    if (out_nb_symbols != NULL) { *out_nb_symbols = n_symbol; }
    if (out_nb_symbols_payload != NULL) { *out_nb_symbols_payload = n_symbol_payload; }
    if (out_t_symbol_us != NULL) { *out_t_symbol_us = t_symbol_us; }

    return toa_us;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
void _meas_time_start(struct timeval *tm) {
#if (DEBUG_PERF > 0) && (DEBUG_PERF <= 5)
    gettimeofday(tm, NULL);
#endif
}

void _meas_time_stop(int debug_level, struct timeval start_time, const char *str) {
#if (DEBUG_PERF > 0) && (DEBUG_PERF <= 5)
    struct timeval tm;
    double time_ms;
    char *indent[] = { "", " ..", " ....", " ......", " ........" };

    gettimeofday(&tm, NULL);

    time_ms = (tm.tv_sec - start_time.tv_sec) * 1000.0 + (tm.tv_usec - start_time.tv_usec) / 1000.0;
    if ((debug_level > 0) && (debug_level <= DEBUG_PERF)) {
        printf("PERF:%s %s %f ms\n", indent[debug_level - 1], str, time_ms);
    }
#endif
}
#pragma GCC diagnostic pop

void timeout_start(struct timeval * start) {
    gettimeofday(start, NULL);
}

int timeout_check(struct timeval start, uint32_t timeout_ms) {
    struct timeval tm;
    struct timeval diff;
    uint32_t ms;

    gettimeofday(&tm, NULL);
    TIMER_SUB(&tm, &start, &diff);
    ms = diff.tv_sec * 1000 + diff.tv_usec / 1000;
    return (ms >= timeout_ms) ? -1 : 0;
}
