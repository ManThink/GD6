# GD6

基于 ESP32-S3、SX1302 和双 SX1250 的 LoRaWAN 网关，支持以太网、4G、WiFi 与 Web 管理。

An ESP32-S3 LoRaWAN gateway with an SX1302 concentrator, dual SX1250 RF front ends, Ethernet, 4G, WiFi, and web management.

**完整说明 / Full guide:** [简体中文](./README.zh-CN.md) | [English](./README.en.md)

## 按用途查找 / Find what you need

| 想做什么 / Task | 中文文档 / Chinese | English documentation | 相关目录或文件 / Files |
| --- | --- | --- | --- |
| 了解硬件、引脚与功能 / Hardware, pins, and features | [项目说明](./README.zh-CN.md#硬件规格) | [Hardware guide](./README.en.md#hardware-specifications) | [hardware/](./hardware/), [BOM](./hardware/BOM_GD61x_V1.8.xls), [GD6.png](./GD6.png) |
| 编译、选择区域与烧录 / Build, select a region, and flash | [构建与烧录](./README.zh-CN.md#构建与烧录) | [Build and flash](./README.en.md#building-and-flashing) | [platformio.ini](./platformio.ini), [scripts/](./scripts/), [data/regions/](./data/regions/) |
| 使用浏览器串口烧录工具 / Browser serial flashing | [烧录工具](./tools/flasher/README.md) | [Serial flasher](./tools/flasher/README.en.md) | [tools/flasher/](./tools/flasher/) |
| 开发 Web 控制台 / Develop the web console | [前端说明](./frontend/README.md) | [Frontend guide](./frontend/README.en.md) | [frontend/src/](./frontend/src/), [frontend/e2e/](./frontend/e2e/) |
| 通过 MQTT 远程配置 / Configure remotely over MQTT | [联调协议](./docs/mqtt-remote-config-protocol.md) | [Integration protocol](./docs/mqtt-remote-config-protocol.en.md) | [remote_config.c](./src/remote_config.c), [config_rpc.c](./src/config_rpc.c) |
| 查 REST API 与默认配置 / REST API and defaults | [配置方式](./README.zh-CN.md#配置方式) | [Configuration](./README.en.md#configuration) | [web_server.c](./src/web_server.c), [data/](./data/) |
| 阅读固件与 LoRa 协议实现 / Firmware and LoRa implementation | [启动流程](./README.zh-CN.md#启动流程) | [Startup sequence](./README.en.md#startup-sequence) | [src/](./src/), [components/](./components/) |

## 目录架构 / Repository layout

```text
gd6-open/
├── README.md                      # 文档入口 / Documentation entry point
├── README.zh-CN.md                 # 中文项目说明 / Chinese project guide
├── README.en.md                    # 英文项目说明 / English project guide
├── docs/                          # MQTT 远程配置协议（中英）/ MQTT protocol (ZH/EN)
├── hardware/                      # 硬件设计工程 / Hardware design project
│   ├── GD61x.eprj2
│   ├── BOM_GD61x_V1.8.xls          # 网关物料清单 / Gateway bill of materials
│   └── BOM_GD6-Downloader_V1.2.xls # 下载器物料清单 / Downloader bill of materials
├── GD6.png                        # 硬件图片 / Hardware image
├── src/                           # 网关固件：网络、配置、API、OTA / Gateway firmware
├── components/                    # LoRa 与蜂窝组件 / LoRa and cellular components
│   ├── packet_forwarder/          # Semtech UDP packet forwarder
│   ├── basicstation/              # Semtech BasicStation (LNS)
│   ├── sx1302_hal/                 # SX1302 硬件抽象层 / Hardware abstraction layer
│   └── esp_modem/                 # 蜂窝调制解调器组件 / Cellular modem component
├── frontend/                      # Web 控制台源码与测试 / Web console source and tests
│   ├── src/                       # 页面、API、组件与翻译 / Pages, API, components, translations
│   └── e2e/                       # 浏览器端到端测试 / Browser end-to-end tests
├── data/                          # SPIFFS 镜像输入 / SPIFFS image inputs
│   ├── regions/                   # LoRaWAN 各区域默认配置 / Regional defaults
│   └── web/                       # 前端构建产物 / Generated frontend files
├── scripts/                       # 区域构建、版本同步与固件回归测试 / Build and test scripts
├── tools/flasher/                 # 独立串口烧录工具（中英说明）/ Standalone serial flasher
├── include/                       # 项目头文件预留目录 / Reserved project headers
├── lib/                           # 私有库预留目录 / Reserved private libraries
├── platformio.ini                 # 固件构建入口 / Firmware build configuration
├── sdkconfig.defaults             # ESP-IDF 默认配置 / ESP-IDF defaults
├── partitions.csv                 # Flash 分区布局 / Flash partition layout
└── version.txt                    # 固件版本 / Firmware version
```

目录树展示主要入口；更细的模块说明见[中文目录结构](./README.zh-CN.md#目录结构)或 [English directory structure](./README.en.md#directory-structure)。`data/web/` 由 `frontend/` 构建生成；修改界面请从 `frontend/src/` 开始。

The tree shows the main entry points. See the language-specific guides for a detailed module map. `data/web/` is generated from `frontend/`; start in `frontend/src/` when changing the interface.

项目文档保留独立的中文和英文版本，页面顶部可切换语言。第三方组件文档保留上游原文。

Project documentation has separate Chinese and English versions, linked at the top of each page. Third-party component documentation retains its upstream language.
