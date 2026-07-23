idf_component_register(
    SRCS
        "src/loragw_aux.c"
        "src/loragw_cal.c"
        "src/loragw_com.c"
        "src/loragw_debug.c"
        "src/loragw_hal.c"
        "src/loragw_reg.c"
        "src/loragw_spi.c"
        "src/loragw_sx1250.c"
        "src/loragw_sx125x.c"
        "src/loragw_sx1302.c"
        "src/loragw_sx1302_rx.c"
        "src/loragw_sx1302_timestamp.c"

        # stubs (kept so the HAL still links; no-op implementations)
        "src/loragw_ad5338r.c"
        "src/loragw_gps.c"
        "src/loragw_i2c.c"
        "src/loragw_lbt.c"
        "src/loragw_mcu.c"
        "src/loragw_stts751.c"
        "src/loragw_sx1261.c"
        "src/loragw_usb.c"
        "src/sx1250_usb.c"
        "src/sx1261_com.c"
        "src/sx1261_spi.c"
        "src/sx1261_usb.c"

        # real SPI paths for SX1250/SX125x radios (go through loragw_spi)
        "src/sx1250_com.c"
        "src/sx1250_spi.c"
        "src/sx125x_com.c"
        "src/sx125x_spi.c"

        # third-party helpers bundled by upstream
        "parson/parson.c"
        "tinymt32/tinymt32.c"
    INCLUDE_DIRS
        "include"
        "parson"
        "tinymt32"
    PRIV_INCLUDE_DIRS
        "src"       # for the .var firmware headers
    REQUIRES
        driver      # SPI master / GPIO drivers
        esp_rom     # esp_rom_delay_us
    PRIV_REQUIRES
        log
)

# sx1302_hal was written as a Linux library with broad -Wall settings. The
# ESP-IDF component build enables -Wall too, but a handful of upstream files
# trip warnings that we do not want to patch inline (format strings, unused
# variables in conditional debug branches, etc.). Quiet them here so our own
# application code stays -Werror-friendly.
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-format
    -Wno-format-extra-args
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-unused-function
    -Wno-missing-field-initializers
    -Wno-sign-compare
    -Wno-implicit-fallthrough
    -Wno-maybe-uninitialized
    -Wno-type-limits
    -Wno-parentheses
    -Wno-address
    -Wno-absolute-value
    -Wno-char-subscripts
    -Wno-pointer-sign
)
