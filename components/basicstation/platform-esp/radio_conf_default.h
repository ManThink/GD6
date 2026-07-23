#pragma once
/* P1 bring-up 用最小 sx130x radio 配置（BasicStation schema）。
 * 真值取自 data/global_conf.json（radio_0/1 freq、SX1250、clksrc=0）。
 * 仅为验证 lgw_start 成功；信道平面非最终，P2+ 由 LNS router_config 下发。 */
#define BS_HWSPEC "sx1301/1"

/* station.conf：提供射频【硬件】设置（芯片类型/rssi/tx 增益表/clksrc）。
 * P2 station 模式下，sx130xconf_parse_setup 先读本 station.conf 填硬件默认，
 * 再叠加 LNS（TTN）router_config 下发的【信道平面】（freq/enable/chan_*）。
 * 二者合入同一 struct（中间不 memset），故此处的 radio type 等会被保留、
 * 与 LNS 的 freq 合并。缺它则 radio type=0 → lgw_rxrf_setconf 失败（status 0x08）。
 * 取自上游 corecell-TTN 示例（examples/corecell/lns-ttn/station.conf，
 * 即 SX1302 + 双 SX1250 参考设计 = 本板硬件）；不含 freq/channel（由 LNS 给）。 */
static const char BS_STATION_CONF_JSON[] =
"{ \"SX1302_conf\": {"
  "\"lorawan_public\": true,"
  "\"clksrc\": 0,"
  "\"full_duplex\": false,"
  "\"radio_0\": {"
    "\"type\": \"SX1250\","
    "\"rssi_offset\": -215.4,"
    "\"rssi_tcomp\": {\"coeff_a\": 0, \"coeff_b\": 0, \"coeff_c\": 20.41, \"coeff_d\": 2162.56, \"coeff_e\": 0},"
    "\"tx_enable\": true,"
    "\"antenna_gain\": 0,"
    "\"tx_gain_lut\": ["
      "{\"rf_power\": 12, \"pa_gain\": 0, \"pwr_idx\": 15},"
      "{\"rf_power\": 13, \"pa_gain\": 0, \"pwr_idx\": 16},"
      "{\"rf_power\": 14, \"pa_gain\": 0, \"pwr_idx\": 17},"
      "{\"rf_power\": 15, \"pa_gain\": 0, \"pwr_idx\": 19},"
      "{\"rf_power\": 16, \"pa_gain\": 0, \"pwr_idx\": 20},"
      "{\"rf_power\": 17, \"pa_gain\": 0, \"pwr_idx\": 22},"
      "{\"rf_power\": 18, \"pa_gain\": 1, \"pwr_idx\": 1},"
      "{\"rf_power\": 19, \"pa_gain\": 1, \"pwr_idx\": 2},"
      "{\"rf_power\": 20, \"pa_gain\": 1, \"pwr_idx\": 3},"
      "{\"rf_power\": 21, \"pa_gain\": 1, \"pwr_idx\": 4},"
      "{\"rf_power\": 22, \"pa_gain\": 1, \"pwr_idx\": 5},"
      "{\"rf_power\": 23, \"pa_gain\": 1, \"pwr_idx\": 6},"
      "{\"rf_power\": 24, \"pa_gain\": 1, \"pwr_idx\": 7},"
      "{\"rf_power\": 25, \"pa_gain\": 1, \"pwr_idx\": 9},"
      "{\"rf_power\": 26, \"pa_gain\": 1, \"pwr_idx\": 11},"
      "{\"rf_power\": 27, \"pa_gain\": 1, \"pwr_idx\": 14}"
    "]"
  "},"
  "\"radio_1\": {"
    "\"type\": \"SX1250\","
    "\"rssi_offset\": -215.4,"
    "\"rssi_tcomp\": {\"coeff_a\": 0, \"coeff_b\": 0, \"coeff_c\": 20.41, \"coeff_d\": 2162.56, \"coeff_e\": 0},"
    "\"tx_enable\": false"
  "}"
"} }";

/* BasicStation sx130x 信道配置（数组，slot 0 = 单芯片）。
 * clksrc=0 对应 SX1302 硬件接线；radio_0/1 freq 来自 data/global_conf.json。 */
static const char BS_RADIO_CONF_JSON[] =
"[{"
  "\"clksrc\": 0,"
  "\"lorawan_public\": true,"
  "\"radio_0\": { \"enable\": true, \"type\": \"SX1250\", \"freq\": 923600000, \"rssi_offset\": -215.4, \"tx_enable\": true },"
  "\"radio_1\": { \"enable\": true, \"type\": \"SX1250\", \"freq\": 924200000, \"rssi_offset\": -215.4, \"tx_enable\": false },"
  "\"chan_multiSF_0\": { \"enable\": true, \"radio\": 0, \"if\": -400000 },"
  "\"chan_multiSF_1\": { \"enable\": true, \"radio\": 0, \"if\": -200000 },"
  "\"chan_multiSF_2\": { \"enable\": true, \"radio\": 0, \"if\": 0 },"
  "\"chan_multiSF_3\": { \"enable\": true, \"radio\": 0, \"if\": 200000 },"
  "\"chan_multiSF_4\": { \"enable\": true, \"radio\": 1, \"if\": -200000 },"
  "\"chan_multiSF_5\": { \"enable\": true, \"radio\": 1, \"if\": 0 },"
  "\"chan_multiSF_6\": { \"enable\": true, \"radio\": 1, \"if\": 200000 },"
  "\"chan_multiSF_7\": { \"enable\": true, \"radio\": 1, \"if\": 400000 }"
"}]";
