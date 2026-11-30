# GD6

An ESP32-S3 LoRaWAN gateway with an SX1302 concentrator, dual SX1250 RF front ends, Ethernet, 4G, WiFi, and web management.

**Documentation:** [English guide](./README.en.md) | [简体中文](./README.zh-CN.md)

## Find what you need

| Task | Guide | Related files |
| --- | --- | --- |
| Hardware, pins, and features | [Hardware guide](./README.en.md#hardware-specifications) | [hardware/](./hardware/), [BOM](./hardware/BOM_GD61x_V1.8.xls), [GD6.png](./GD6.png) |
| Build, select a region, and flash | [Build and flash](./README.en.md#building-and-flashing) | [platformio.ini](./platformio.ini), [scripts/](./scripts/), [data/regions/](./data/regions/) |
| Browser serial flashing | [Serial flasher](./tools/flasher/README.en.md) | [tools/flasher/](./tools/flasher/) |
| Windows desktop flashing | [Desktop flasher](./tools/flasher-desktop/README.en.md) · [Illustrated Manual](./tools/flasher-desktop/MANUAL.en.md) · [Word (.docx)](./docs/GD6_Flasher_Desktop_User_Manual_EN.docx) | [tools/flasher-desktop/](./tools/flasher-desktop/) |
| Develop the web console | [Frontend guide](./frontend/README.en.md) | [frontend/src/](./frontend/src/), [frontend/e2e/](./frontend/e2e/) |
| Configure remotely over MQTT | [Integration protocol](./docs/mqtt-remote-config-protocol.en.md) | [remote_config.c](./src/remote_config.c), [config_rpc.c](./src/config_rpc.c) |
| REST API and defaults | [Configuration](./README.en.md#configuration) | [web_server.c](./src/web_server.c), [data/](./data/) |
| Firmware and LoRa implementation | [Startup sequence](./README.en.md#startup-sequence) | [src/](./src/), [components/](./components/) |

## Repository layout

```text
gd6-open/
├── README.md                      # Documentation entry point
├── README.zh-CN.md                 # Chinese project guide
├── README.en.md                    # English project guide
├── docs/                          # MQTT protocol (ZH/EN)
├── hardware/                      # Hardware design project
│   ├── GD61x.eprj2
│   ├── BOM_GD61x_V1.8.xls          # Gateway bill of materials
│   └── BOM_GD6-Downloader_V1.2.xls # Downloader bill of materials
├── GD6.png                        # Hardware image
├── src/                           # Gateway firmware
├── components/                    # LoRa and cellular components
│   ├── packet_forwarder/          # Semtech UDP packet forwarder
│   ├── basicstation/              # Semtech BasicStation (LNS)
│   ├── sx1302_hal/                 # Hardware abstraction layer
│   └── esp_modem/                 # Cellular modem component
├── frontend/                      # Web console source and tests
│   ├── src/                       # Pages, API, components, translations
│   └── e2e/                       # Browser end-to-end tests
├── data/                          # SPIFFS image inputs
│   ├── regions/                   # Regional defaults
│   └── web/                       # Generated frontend files
├── scripts/                       # Build and test scripts
├── tools/flasher/                 # Standalone browser serial flasher
├── tools/flasher-desktop/         # Offline Windows desktop flasher (Electron)
├── include/                       # Reserved project headers
├── lib/                           # Reserved private libraries
├── platformio.ini                 # Firmware build configuration
├── sdkconfig.defaults             # ESP-IDF defaults
├── partitions.csv                 # Flash partition layout
└── version.txt                    # Firmware version
```

The tree shows the main entry points. See the [detailed directory structure](./README.en.md#directory-structure) for a full module map. `data/web/` is generated from `frontend/`; start in `frontend/src/` when changing the interface.

Project documentation is available in English and Chinese. Use the language links at the top of each guide to switch languages. Third-party component documentation retains its upstream language.
