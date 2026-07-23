/* ESP32-S3 stub: GPS/GNSS UART is not wired on this port. The full NMEA/UBX
 * parser and time-reference logic would pull in <termios.h>; we bypass it and
 * report LGW_GPS_ERROR from every accessor. Classes A/C LoRaWAN do not require
 * GPS synchronization. */
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include <termios.h>
#include "loragw_gps.h"

int lgw_gps_enable(char *tty_path, char *gps_familly, speed_t target_brate, int *fd_ptr) {
    (void)tty_path; (void)gps_familly; (void)target_brate;
    if (fd_ptr) *fd_ptr = -1;
    return LGW_GPS_ERROR;
}

int lgw_gps_disable(int fd) {
    (void)fd;
    return LGW_GPS_ERROR;
}

enum gps_msg lgw_parse_nmea(const char *serial_buff, int buff_size) {
    (void)serial_buff; (void)buff_size;
    return IGNORED;
}

enum gps_msg lgw_parse_ubx(const char *serial_buff, size_t buff_size, size_t *msg_size) {
    (void)serial_buff; (void)buff_size;
    if (msg_size) *msg_size = 0;
    return IGNORED;
}

int lgw_gps_get(struct timespec *utc, struct timespec *gps_time,
                struct coord_s *loc, struct coord_s *err) {
    (void)utc; (void)gps_time; (void)loc; (void)err;
    return LGW_GPS_ERROR;
}

int lgw_gps_sync(struct tref *ref, uint32_t count_us,
                 struct timespec utc, struct timespec gps_time) {
    (void)ref; (void)count_us; (void)utc; (void)gps_time;
    return LGW_GPS_ERROR;
}

int lgw_cnt2utc(struct tref ref, uint32_t count_us, struct timespec *utc) {
    (void)ref; (void)count_us; (void)utc;
    return LGW_GPS_ERROR;
}

int lgw_utc2cnt(struct tref ref, struct timespec utc, uint32_t *count_us) {
    (void)ref; (void)utc; (void)count_us;
    return LGW_GPS_ERROR;
}

int lgw_cnt2gps(struct tref ref, uint32_t count_us, struct timespec *gps_time) {
    (void)ref; (void)count_us; (void)gps_time;
    return LGW_GPS_ERROR;
}

int lgw_gps2cnt(struct tref ref, struct timespec gps_time, uint32_t *count_us) {
    (void)ref; (void)gps_time; (void)count_us;
    return LGW_GPS_ERROR;
}
