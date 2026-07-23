#pragma once
#ifdef __cplusplus
extern "C" {
#endif

/* phase 5 上行驱动二选一。值持久化在 /spiffs/global_conf.json 顶层 "uplink_driver"。 */
typedef enum {
    UPLINK_PKTFWD = 0,   /* UDP packet forwarder（默认/生产） */
    UPLINK_STATION = 1,  /* BasicStation station（wss/TLS → LNS） */
} uplink_driver_t;

/* 读 global_conf.json 的 uplink_driver 字段；缺失/非法 → UPLINK_PKTFWD。 */
uplink_driver_t uplink_driver_get(void);

/* 枚举 → 规范串（"pktfwd" / "station"）。 */
const char *uplink_driver_str(uplink_driver_t d);

/* 串 → 枚举；非法/NULL → UPLINK_PKTFWD。 */
uplink_driver_t uplink_driver_parse(const char *s);

#ifdef __cplusplus
}
#endif
