idf_component_register(
    SRCS
        "src/pkt_fwd.c"
        "src/lora_pkt_fwd.c"
        "src/jitqueue.c"
        "src/base64.c"
    INCLUDE_DIRS
        "include"
    PRIV_INCLUDE_DIRS
        "src"
    REQUIRES
        sx1302_hal       # loragw_hal.h, parson, tinymt32
        lwip             # sockets
    PRIV_REQUIRES
        log
        pthread
        spiffs
        esp_timer
)

# Upstream packet_forwarder was written against glibc with laxer warnings.
# Silence the noisy ones so it can coexist with ESP-IDF's -Wall build.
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
    -Wno-deprecated-declarations
)
