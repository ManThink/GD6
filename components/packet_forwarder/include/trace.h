/*
 / _____)             _              | |
( (____  _____ ____ _| |_ _____  ____| |__
 \____ \| ___ |    (_   _) ___ |/ ___)  _ \
 _____) ) ____| | | || |_| ____( (___| | | |
(______/|_____)_|_|_| \__)_____)\____)_| |_|
  (C)2019 Semtech

Description:
    LoRa concentrator : Packet Forwarder trace helpers

License: Revised BSD License, see LICENSE.TXT file include in the project
*/


#ifndef _LORA_PKTFWD_TRACE_H
#define _LORA_PKTFWD_TRACE_H

#include "pkt_fwd.h"   /* pkt_fwd_log_printf(): tee to UART console + system log */

#define DEBUG_PKT_FWD   0
#define DEBUG_JIT       0
#define DEBUG_JIT_ERROR 1
#define DEBUG_TIMERSYNC 0
#define DEBUG_BEACON    0
#define DEBUG_LOG       1

/* ESP32 port: upstream wrote user output straight to stdout via printf/fprintf,
 * which bypasses the esp_log vprintf hook that sys_log uses. Route everything
 * (including bare printf such as the periodic stat report) through the tee so it
 * is both printed to UART and mirrored into the in-RAM log feeding the web UI. */
#define printf(...) pkt_fwd_log_printf(__VA_ARGS__)
#define MSG(args...) pkt_fwd_log_printf(args) /* message that is destined to the user */
#define MSG_DEBUG(FLAG, fmt, ...)                                                                          \
            do  {                                                                                          \
                if (FLAG)                                                                                  \
                    pkt_fwd_log_printf("%s:%d:%s(): " fmt, __FILE__, __LINE__, __FUNCTION__, ##__VA_ARGS__);\
            } while (0)
#define MSG_PRINTF(FLAG, fmt, ...)                                                                         \
            do  {                                                                                         \
                if (FLAG)                                                                                 \
                    pkt_fwd_log_printf(fmt, ##__VA_ARGS__); \
            } while (0)

#endif
/* --- EOF ------------------------------------------------------------------ */
