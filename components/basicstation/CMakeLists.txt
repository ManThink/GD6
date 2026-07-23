idf_component_register(
    SRCS
        "platform-esp/bs_station.c"
        "platform-esp/sys_esp.c"
        "platform-esp/station_status.c"
        "src/rt.c" "src/uj.c" "src/xq.c" "src/log.c" "src/lora.c" "src/crc32.c"
        "src/s2conf.c"
        "src/selftest_xq.c" "src/selftest_lora.c" "src/selftest_rt.c"
        "src/selftest_ujdec.c" "src/selftest_ujenc.c" "src/selftest_xprintf.c"
        "src/ral.c" "src/ral_lgw.c" "src/sx130xconf.c" "src/timesync.c"
        "src/aio.c" "src/net.c" "src/tls.c" "src/tc.c" "src/s2e.c" "src/cups.c"
    INCLUDE_DIRS
        "include"
    PRIV_INCLUDE_DIRS
        "src" "bs_cfg" "lgw_shim/include" "platform-esp"
    REQUIRES
        sx1302_hal
        spiffs
        esp_timer
        esp_system
        esp_driver_gpio
        lwip
        mbedtls
        esp-tls
)

# 上游核心：注入 CFG 宏 + 放宽警告（仿 packet_forwarder）
set(BS_UPSTREAM_SRCS
    src/rt.c src/uj.c src/xq.c src/log.c src/lora.c src/crc32.c src/s2conf.c
    src/selftest_xq.c src/selftest_lora.c src/selftest_rt.c
    src/selftest_ujdec.c src/selftest_ujenc.c src/selftest_xprintf.c
    src/ral.c src/ral_lgw.c src/sx130xconf.c src/timesync.c
    src/aio.c src/net.c src/tls.c src/tc.c src/s2e.c src/cups.c)
foreach(f ${BS_UPSTREAM_SRCS})
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS
        "-include;${CMAKE_CURRENT_SOURCE_DIR}/bs_cfg/bs_cfgdefs.h;\
-Wno-format;-Wno-unused-variable;-Wno-unused-but-set-variable;-Wno-unused-function;\
-Wno-missing-field-initializers;-Wno-sign-compare;-Wno-implicit-fallthrough;\
-Wno-maybe-uninitialized;-Wno-type-limits;-Wno-parentheses;-Wno-address;\
-Wno-deprecated-declarations;-Wno-char-subscripts;-Wno-pointer-sign;\
-Wno-strict-prototypes;-Wno-incompatible-pointer-types;-Wno-int-conversion")
endforeach()
# platform-esp/ 也需 CFG 宏，但保持严格 -Wall（仅 -include，不挂 -Wno-*）
set_source_files_properties(platform-esp/sys_esp.c platform-esp/bs_station.c platform-esp/station_status.c
    PROPERTIES COMPILE_OPTIONS
    "-include;${CMAKE_CURRENT_SOURCE_DIR}/bs_cfg/bs_cfgdefs.h")
