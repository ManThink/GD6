# This file was automatically generated for projects
# without default 'CMakeLists.txt' file.

FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)

idf_component_register(
    SRCS ${app_sources}
    INCLUDE_DIRS "."
    EMBED_FILES
        ${CMAKE_SOURCE_DIR}/.embed_gen/global_conf.json
        ${CMAKE_SOURCE_DIR}/.embed_gen/wifi_ap.json
        ${CMAKE_SOURCE_DIR}/.embed_gen/eth_config.json
        ${CMAKE_SOURCE_DIR}/.embed_gen/cellular_config.json
        ${CMAKE_SOURCE_DIR}/.embed_gen/mqtt_bridge_config.json
        ${CMAKE_SOURCE_DIR}/.embed_gen/remote_config.json
    REQUIRES
        esp_eth
        esp_netif
        esp_event
        esp_driver_spi
        esp_driver_gpio
        esp_driver_uart
        driver
        lwip
        esp_http_client
        esp_http_server
        esp-tls
        esp_wifi
        nvs_flash
        spi_flash
        esp_hw_support
        spiffs
        sx1302_hal
        packet_forwarder
        basicstation
        esp_modem
        mqtt
        esp_timer
        mbedtls
        app_update
        esp_app_format
)
