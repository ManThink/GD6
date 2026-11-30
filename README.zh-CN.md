# GD6

[简体中文](./README.zh-CN.md) | [English](./README.en.md) | [返回项目导航 / Project navigation](README.md)

基于 ESP32-S3 的 LoRaWAN 网关：运行 Semtech packet forwarder（可切换为 BasicStation），使用 SX1302 + 双 SX1250 射频前端。以 W5500 SPI 以太网为主上行链路，可选 4G 蜂窝（UART PPP）与 WiFi STA 作为备份链路自动主备切换，并提供 WiFi Soft-AP 配置回退与全功能 Web 管理界面 / REST API。

构建栈为 **PlatformIO + ESP-IDF**（`framework = espidf`，platform 钉死 `espressif32 @ 6.13.0` = IDF 5.5），目标板 `esp32-s3-devkitc-1`。

## 快速导航

| 你想做什么 | 从这里开始 |
| --- | --- |
| 查硬件设计、物料和引脚 | [硬件工程](./hardware/GD61x.eprj2)、[BOM](./hardware/BOM_GD61x_V1.8.xls)、[硬件规格](#硬件规格) |
| 编译固件或选择 LoRaWAN 区域 | [构建与烧录](#构建与烧录)、[区域模板](./data/regions/)、[构建脚本](./scripts/build_regions.py) |
| 用浏览器烧录设备 | [串口烧录工具说明](./tools/flasher/README.md) |
| 用 Windows 桌面端离线烧录 | [桌面端说明](./tools/flasher-desktop/README.md) · [图文使用说明书（Markdown）](./tools/flasher-desktop/MANUAL.md) · [Word 说明书（.docx）](./docs/GD6_Flasher桌面端使用说明书.docx) |
| 修改 Web 控制台、运行前端测试 | [前端说明](./frontend/README.md)、[功能页面](./frontend/src/features/)、[界面翻译](./frontend/src/i18n/) |
| 对接 MQTT 远程配置 | [完整联调协议](./docs/mqtt-remote-config-protocol.md) |
| 查 REST API 或配置文件 | [配置方式](#配置方式)、[默认配置目录](./data/) |
| 阅读固件和组件 | [目录结构](#目录结构)、[启动流程](#启动流程)、[固件源码](./src/)、[组件](./components/) |

## 硬件规格

| 项目 | 说明 |
|------|------|
| **MCU** | ESP32-S3 (ESP32-S3-DevKitC-1, WROOM-1 N8R8) |
| **Flash** | 8MB，**QIO（四线）@ 80MHz** |
| **PSRAM** | 8MB Octal PSRAM @ 80MHz |
| **以太网** | W5500 SPI 以太网控制器 (SPI2_HOST) —— 主上行 |
| **LoRa 集中器** | Semtech SX1302 + 双 SX1250 射频前端 (SPI3_HOST) |
| **蜂窝** | 4G 模组 (A7670C 系列)，UART PPP 拨号 —— 备份上行 |
| **WiFi** | ESP32-S3 内置，Soft-AP（配置回退）+ STA（备份上行） |

> WROOM-1 的 flash 是四线，`sdkconfig.defaults` 显式关闭八线 flash（`CONFIG_ESPTOOLPY_OCT_FLASH=n`）；否则 bootloader 按 OPI 读四线 flash 会持续复位。

### W5500 以太网引脚 (SPI2_HOST，`src/ethernet_w5500.h`)

| 信号 | GPIO |
|------|------|
| MISO | 12 |
| MOSI | 11 |
| SCLK | 13 |
| CS   | 10 |
| INT  | 14 |
| RST  | 21 |
| PWR（供电控制） | 47 |

SPI 时钟 20 MHz。

### SX1302 LoRa 集中器引脚 (SPI3_HOST，`components/sx1302_hal/Kconfig`)

| 信号 | GPIO |
|------|------|
| MISO | 5 |
| MOSI | 6 |
| SCLK | 4 |
| CS   | 7 |
| RESET | 15 |
| POWER_EN | **-1（禁用）** |

SPI 时钟 8 MHz（1–16 MHz 可配）。SX1302 自身的 POWER_EN 已禁用，射频供电改由下方共用电源轨统一控制。

### 板级共用/控制引脚

| 信号 | GPIO | 说明 |
|------|------|------|
| 外设共用电源使能 | 3 | LoRa + 4G 共用电源轨，高电平有效，开机由 `src/periph_power.c` 冷上电一次 |
| 4G UART TX / RX | 17 / 18 | UART1 |
| 4G UART MCU RTS / MCU CTS | 16 / 8 | 同名接模组 RTS（输入）/ 模组 CTS（输出）；启动 115200 二线，AT+IPR 后立刻切到 921600 再开硬件流控 |
| 4G 模组复位 | 42 | |
| 状态指示灯 | 9 | 高电平点亮（`src/status_led.c`） |
| 外部看门狗踢狗 | 39 | 状态灯点亮即喂狗 |
| 恢复出厂按键 | 48 | 低电平有效，长按触发 |

## 功能特性

- **LoRa 数据包转发**：运行 Semtech 标准 packet forwarder（UDP），支持上/下行与 JiT 下行调度；亦可切换为 **BasicStation**（LNS/WSS 协议栈）
- **多上行链路主备切换**（`src/net_route_mgr.c`）：以太网 / 4G PPP / WiFi STA 三链路，默认以太网优先，链路故障自动 fallback、恢复后切回
- **W5500 以太网**：DHCP / 静态 IP 双模式，SNTP 时间同步（默认 ntp.aliyun.com 等 3 源，可在控制台修改）
- **蜂窝 4G**（`src/cellular_4g.c`）：UART PPP 拨号（启动 115200 二线，协商硬件流控后升到 921600），非阻塞后台 supervisor，SIM/注册/信号/运营商状态经 AT 命令查询
- **WiFi**：Soft-AP 配置回退网络 + STA 上行 + 扫描
- **Web 管理界面 + REST API**：以太网/WiFi/LoRa/4G/时间同步配置、实时状态、日志、文件系统、固件升级、用户管理
- **MQTT 桥接**（`src/mqtt_bridge.c`）：UDP↔MQTT 上下行桥，独立 TLS 连接
- **远程 MQTT 配置通道**（`src/remote_config.c`）：与桥接完全隔离的独立 MQTT 连接，远程读写配置 + 触发重启，RPC 鉴权 = 设备登录密码
- **固件 OTA**（`src/ota_update.c`）：Web 上传固件 → 校验（magic/SHA256）→ 写入备用 OTA 槽 → 切换启动分区 → 重启（双 A/B 分区）
- **配置持久化**：所有配置以 JSON 存储在 SPIFFS 分区，重启不丢失
- **登录鉴权**（`src/auth.c`）：密码（NVS）+ token，REST 与 MQTT 远程通道共用
- **恢复出厂 / 状态灯 / 外部看门狗**：见下

## 目录结构

```text
├── README.md                      # 双语文档入口与按用途导航
├── README.zh-CN.md / README.en.md  # 中文 / 英文项目说明
├── docs/                          # MQTT 远程配置完整联调协议（中英）
├── hardware/GD61x.eprj2            # 硬件设计工程
├── hardware/BOM_GD61x_V1.8.xls     # 网关物料清单
├── hardware/BOM_GD6-Downloader_V1.2.xls  # 下载器物料清单
├── GD6.png                        # 硬件图片
├── src/                           # 主应用代码（严格 -Wall）
│   ├── main.c                     # 入口，分 6 阶段启动 (phase 0~5)
│   ├── ethernet_w5500.c/h         # W5500 SPI 以太网驱动
│   ├── cellular_4g.c/h            # 4G 模组 UART PPP 拨号
│   ├── net_route_mgr.c/h          # 以太网/4G/WiFi 主备路由切换
│   ├── wifi_ap.c/h                # WiFi Soft-AP + STA
│   ├── web_server.c/h             # HTTP REST API + 静态文件服务
│   ├── config_rpc.c/h             # 配置核心（解析→校验→落盘→应用）
│   ├── auth.c/h                   # 登录密码 + token
│   ├── mqtt_bridge.c/h            # UDP↔MQTT 桥
│   ├── remote_config.c/h          # 远程 MQTT 配置 RPC 通道
│   ├── ota_update.c/h             # 固件 OTA
│   ├── sys_log.c/h                # 内存环形日志（/api/logs）
│   ├── uplink_driver.c/h          # pktfwd / station 上行驱动选择
│   ├── periph_power.c/h           # 外设共用电源使能
│   ├── status_led.c/h             # 状态灯 + 外部看门狗踢狗
│   ├── factory_reset.c/h          # 按键恢复出厂
│   ├── fault_alarm.c/h            # 故障告警
│   └── sx1302_selftest.c/h        # SX1302 硬件复位 + 自检
├── components/
│   ├── packet_forwarder/          # Semtech lora_pkt_fwd（含 ESP32 改造 + parson + tinymt32）
│   ├── sx1302_hal/                # SX1302 HAL（Semtech v2.1.0 移植，spidev→esp spi_master）
│   ├── basicstation/              # Semtech BasicStation 2.0.6（备用上行驱动）
│   └── esp_modem/                 # 4G PPP 模组组件
├── frontend/                      # Web UI 源码（Vite），构建产物落 data/web/
│   ├── src/features/              # 按功能组织的页面及测试
│   ├── src/api/                   # 网关 API 访问
│   ├── src/i18n/                  # 界面国际化
│   ├── e2e/                       # 浏览器端到端测试
│   └── README.md / README.en.md   # 前端开发与验证说明（中英）
├── data/                          # SPIFFS 文件系统镜像（uploadfs 烧录）
│   ├── web/                       # Web UI 静态文件（构建产物）
│   ├── global_conf.json           # 当前激活的 SX1302 射频 + 网关配置
│   ├── regions/                   # 各 LoRaWAN 区域标准的 global_conf 副本
│   ├── eth_config.json            # 以太网配置
│   ├── wifi_ap.json               # WiFi AP/STA 配置
│   ├── cellular_config.json       # 4G 配置
│   ├── mqtt_bridge_config.json    # MQTT 桥配置
│   ├── remote_config.json         # 远程配置通道设置
│   └── ntp_config.json            # NTP 服务器列表与本地时区
├── scripts/
│   ├── embed_defaults_copy.py     # 构建期把 data/ 默认配置同步到 .embed_gen/ 供内嵌
│   ├── build_regions.py           # 按区域一键构建固件 + SPIFFS 镜像
│   ├── version_cmake_pre.py / version_cmake_sync.py  # 固件版本同步
│   └── test_*.py                  # 区域构建与固件回归测试
├── tools/flasher/                 # 独立 WebSerial 烧录工具、固件管理、部署与测试（中英说明）
├── include/                       # 项目头文件预留目录，当前仅含模板说明
├── lib/                           # 私有库预留目录，当前仅含模板说明
├── version.txt                    # 固件版本
├── partitions.csv                 # 自定义双 OTA 分区表
├── platformio.ini                 # PlatformIO 配置
├── sdkconfig.defaults             # SDK 配置真源（flash/PSRAM/板级 GPIO 等）
└── CMakeLists.txt                 # 顶层 CMake（project(GD6)）
```

## 构建与烧录

### 前置要求

- [PlatformIO IDE](https://platformio.org/install)（VS Code 扩展）或 PlatformIO Core CLI
- ESP32-S3 开发板

### 构建固件

```bash
pio run                          # 构建固件
pio run --target upload          # 烧录固件
pio run --target uploadfs        # 由 data/ 烧录 SPIFFS 镜像
pio device monitor               # 串口监视器（115200）
pio run --target menuconfig      # SX1302 引脚 / SPI 配置
pio run --target clean           # 清理 build/
```

### 多区域构建（LoRaWAN 区域标准）

应用代码与频段无关；区域差异在 `global_conf.json`（SPIFFS + 固件内嵌的恢复出厂默认）。
各区域模板在 `data/regions/`（AS923 / EU868 / US915 / AU915 / CN470 / KR920 / IN865）。

```bash
# 列出可用区域与 radio 中心频率
python scripts/build_regions.py --list

# 把某区域设为日常开发默认（覆盖 data/global_conf.json）
python scripts/build_regions.py --activate EU868
pio run && pio run -t uploadfs

# 一键打出全部区域的固件 + SPIFFS（产物按类型在 dist/full/、dist/firmware/ 等目录）
python scripts/build_regions.py

# 只打指定区域
python scripts/build_regions.py EU868 US915 AS923

# 仅重打 SPIFFS（不重编固件，改 conf 时更快）
python scripts/build_regions.py --fs-only AS923
```

产物命名示例（版本取自 `version.txt`）：

| 文件 | 说明 | 烧录偏移 |
|------|------|----------|
| `dist/full/GD6-<ver>-<REGION>-full.bin` | 完整 8 MiB（8,388,608 字节）Flash 镜像 | `0x0` |
| `dist/firmware/GD6-<ver>-<REGION>-firmware.bin` | App（含该区域出厂 conf 内嵌） | `0x20000` |
| `dist/spiffs/GD6-<ver>-<REGION>-spiffs.bin` | SPIFFS（含 `global_conf.json` 等） | `0x5A0000` |
| `dist/bootloader/`、`dist/partition-table/`、`dist/otadata/` | 初烧辅助镜像（有则拷出） | 见 flasher README |
| `dist/global_conf/GD6-<ver>-<REGION>-global_conf.json` | 构建时使用的 conf 副本 | — |
| `dist/build_info/GD6-<ver>-<REGION>-build_info.json` | 构建元数据与偏移表 | — |

完整镜像用于整片初烧：先执行 `python -m esptool --chip esp32s3 erase_flash` 擦除整颗 Flash，再执行 `python -m esptool --chip esp32s3 write_flash 0x0 GD6-<ver>-<REGION>-full.bin` 烧录。该操作会覆盖全部分区和设备数据；需要保留的数据请先备份。

> **注意**：射频前端硬件须匹配目标频段（868 / 915 / 470 等模块不可混用）。  
> 脚本结束后会自动恢复构建前的 `data/global_conf.json`。

### 构建前端

前端源码在 `frontend/`，构建产物落到 `data/web/{index.html, app.js, style.css}`，再由 `uploadfs` 烧入 SPIFFS。**不要直接改 `data/web/*`** —— 它们是生成产物。

```bash
cd frontend && npm install       # 首次
cd frontend && npm run build      # 生成 data/web/
pio run --target uploadfs         # 烧到 SPIFFS
cd frontend && npm run dev        # 本地 dev server（/api/* 经 vite proxy 转发到目标网关）
```

## 启动流程

`app_main()`（`src/main.c`）走一段严格序列，后续阶段容忍前面的非致命失败，确保设备始终能通过 WiFi AP 进入恢复模式：

| 阶段 | 动作 |
|------|------|
| **Phase 0** | NVS + `esp_netif_init` + 默认事件循环（状态灯 / 恢复出厂按键尽早就绪） |
| **Phase 1** | 挂载 SPIFFS（分区标签 `storage`）—— 挂载失败会禁掉 Web 服务器与 packet forwarder |
| **Phase 2** | 启动 WiFi Soft-AP（异步、非阻塞） |
| **Phase 3** | `net_route_mgr` → W5500 以太网（等 DHCP）→ 4G PPP（非阻塞），交给路由管理器做主备切换；任一链路先拿到 IP 即触发 SNTP |
| **Phase 4** | 启动 HTTPD（REST API + 静态文件）+ 远程 MQTT 配置通道 |
| **Phase 5** | SX1302 自检 → 按 `global_conf.json` 的 `uplink_driver` 启动 packet forwarder 或 BasicStation |

## 配置方式

### Web 管理界面

设备启动后通过浏览器访问：
- **以太网**：`http://<设备IP>`（从路由器 DHCP 获取）
- **WiFi AP**：`http://192.168.4.1`（默认 GatewayID `5a53012a00000288` 对应热点 `GD6-5A53012A00000288`）

Soft-AP SSID 正常情况下由 `/spiffs/global_conf.json` 中的 `gateway_conf.gateway_ID` 生成，格式为 `GD6-{大写 GatewayID}`；仅当 GatewayID 缺失或无效时才回退为 `LGW-Config`。以太网 / Wi-Fi STA / 4G 的 DHCP hostname 与该 SSID 相同（不再使用 IDF 默认的 `espressif`）。

页面：系统概览、以太网、WiFi、LNS/LoRa 服务器、频段与射频、4G、远程 MQTT 配置、日志、固件升级、文件系统、用户管理。

### REST API

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/status` | 系统 / 网络 / LoRa / SPIFFS 状态 |
| GET | `/api/device/info` | 设备基础信息（无鉴权）：型号、Gateway ID、MAC、固件版本、构建时间、芯片、频段、上行驱动、运行时间、SDK 版本 |
| POST | `/api/login` · `/api/logout` | 登录 / 登出 |
| PUT | `/api/password` | 修改登录密码 |
| GET | `/api/auth/state` | 登录态查询 |
| GET/PUT | `/api/ethernet` | 以太网配置 |
| GET/PUT | `/api/ntp` | NTP 服务器（最多 3 个）与本地时区；保存立即生效，重启保留 |
| POST | `/api/ethernet/power` | 以太网上电控制 |
| GET/PUT | `/api/wifi` · GET `/api/wifi/scan` | WiFi 配置 / 扫描 |
| GET/PUT | `/api/lora` | LoRa 网关配置（PUT 活重启 pkt_fwd） |
| GET/PUT · GET | `/api/cellular` · `/api/cellular/status` | 4G 配置 / 实时状态 |
| GET/PUT · GET · POST | `/api/wireguard` · `/api/wireguard/status` · `/api/wireguard/keygen` | WireGuard VPN 配置 / 实时状态 / 密钥对生成（支持子网分流与 `0.0.0.0/0` 全局模式，多上行自动漫游） |
| GET/PUT · GET · POST/DELETE | `/api/mqtt_bridge{,/status,/cert}` | MQTT 桥配置 / 状态 / 证书 |
| GET/PUT · GET · POST/DELETE | `/api/remote_config{,/status,/cert}` | 远程配置通道设置 / 状态 / 证书 |
| GET | `/api/station` | BasicStation 状态 |
| GET · DELETE · GET | `/api/logs` · `/api/logs/download` | 日志增量 / 清空 / 下载 |
| GET · POST | `/api/fs` · `/api/fs/upload` | 文件列表 / 上传 |
| GET · POST | `/api/firmware` · `/api/firmware/upload` | 固件信息 / OTA 上传 |
| POST | `/api/restart` | 重启 LoRa 服务或整个系统 |

时间同步页可选择 UTC−12:00 至 UTC+14:00 的常用固定偏移（含半小时和四分之一小时选项），不自动切换夏令时。默认北京时间 UTC+08:00。时区控制本地日志显示，上行报文的 `stat.time`、`rxpk.time` 仍为 UTC。

`PUT /api/ntp` 示例：`{"servers":["ntp.aliyun.com"],"timezone":"CST-8"}`。`timezone` 使用控制台选项对应的 POSIX 值，如 `UTC0`、`UTC5`（UTC−05:00）、`UTC-5:30`（UTC+05:30），仅接受支持的固定偏移；省略时保留已有时区。配置保存在 `ntp_config.json` 的 `ntp.timezone`，旧文件缺少此字段时自动使用默认值。

应用日志捕获启用后，串口 `ESP_LOG` 在时钟有效时增加本地时间前缀，例如 `[2026-11-18 14:21:24.123 +0800] I (12345) main: ...`，保留原来的启动毫秒数。网页日志和下载文件使用采集时记录的同一时间；`GET /api/logs` 增加 `local_time` 字符串，原 `ts_ms` 仍表示启动毫秒数。未对时的日志只显示启动时间，不追溯补写日期；修改时区仅影响之后的新日志。

网页和下载保存完整日志正文，转发器 JSON 不再经过 255/199 字节的截断缓冲。网关在 PSRAM 中保留最近最多 200 条、合计 512 KiB 的日志，容量不足时按整条淘汰最早记录。此预算覆盖转发器约 140 KiB 的最大批量 JSON；内存不足或单条超过缓存容量时整条丢弃，不输出残缺 JSON。网页接口按约 128 KiB 正文分页，超出预算的首条仍完整返回，`last_seq` 指向实际返回的最后一条；下载通过稳定快照分块输出，不受同时写入或清空缓存影响。浏览器同样按整条淘汰旧记录，最多保留 500 条、约 100 万字符，单条日志始终完整显示。

### SPIFFS 配置文件

| 文件 | 说明 |
|------|------|
| `/spiffs/global_conf.json` | SX1302 射频参数 + 网关完整配置（含 `uplink_driver` 选择） |
| `/spiffs/eth_config.json` | 以太网 DHCP / 静态 IP |
| `/spiffs/ntp_config.json` | NTP 服务器列表与时区；缺失时使用出厂默认（北京时间 CST-8） |
| `/spiffs/wifi_ap.json` | WiFi AP（密码/信道/最大连接）+ STA 上行；不包含 AP SSID |
| `/spiffs/cellular_config.json` | 4G APN / 认证信息 / 优先级 |
| `/spiffs/mqtt_bridge_config.json` | MQTT 桥 broker / 账号 / TLS / topic |
| `/spiffs/remote_config.json` | 远程配置通道 broker / 账号 / TLS / topic |

## 默认配置

| 参数 | 默认值 |
|------|--------|
| 网关 ID | `5a53012a00000288` |
| 型号 / 频段 | `GDI618` / `AS923` |
| LoRa Server | `thinklink.manthink.cn:1770`（上/下行同口） |
| 上行驱动 | `pktfwd`（可切 `station`） |
| radio_0 / radio_1 中心频率 | 923.6 MHz / 924.4 MHz |
| WiFi AP SSID / 密码 / IP | `GD6-5A53012A00000288` / `lgw12345678` / `192.168.4.1` |
| DHCP hostname | 与 Soft-AP SSID 相同（默认 `GD6-5A53012A00000288`） |
| SX1302 SPI 频率 | 8 MHz（1–16 MHz 可配） |

> 改完 `data/` 下默认配置后需 `uploadfs`；这些 JSON 同时也是恢复出厂的还原目标（内嵌进固件）。

## 分区表（8 MB，双 OTA）

| 分区 | 类型 | 偏移 | 大小 | 说明 |
|------|------|------|------|------|
| nvs | data/nvs | 0x9000 | 24 KB | 非易失存储 |
| otadata | data/ota | 0xF000 | 8 KB | OTA 启动槽记录 |
| phy_init | data/phy | 0x11000 | 4 KB | PHY 初始化数据 |
| ota_0 | app | 0x20000 | 2.75 MB | 固件槽 A |
| ota_1 | app | 0x2E0000 | 2.75 MB | 固件槽 B |
| storage | data/spiffs | 0x5A0000 | 2.375 MB | Web UI + 配置文件 |

整表正好填满 8 MB。bootloader 默认从 `ota_0` 启动；固件超过 2.75 MB 需重排分区表。

## 固件 OTA

`/api/firmware/upload` 将新固件写入**备用** OTA 槽（`esp_ota_get_next_update_partition`），`esp_ota_end` 校验镜像 magic/SHA256 后 `esp_ota_set_boot_partition` 切换启动分区并重启，实现 A/B 双槽升级。

## 恢复出厂 / 状态灯 / 外部看门狗

- **恢复出厂**（`src/factory_reset.c`）：GPIO48 低电平有效，长按触发。还原动作把固件内嵌的 6 个默认配置 JSON 覆盖回 `/spiffs/*.json`，清除 NVS 登录密码（回默认），保留 `/spiffs/web/*`，最后重启。
- **状态灯**（`src/status_led.c`）：GPIO9 高电平点亮，常态 1s/1s 慢闪心跳 = 正常运行。
- **外部看门狗**：GPIO39，状态灯点亮即产生喂狗脉冲。

## 上行驱动：pkt_fwd vs BasicStation

`global_conf.json` 的 `uplink_driver` 字段选择 phase 5 占用 SX1302 的上行驱动（二者互斥，同一射频前端不可二主）：

- `pktfwd`（默认）—— Semtech UDP packet forwarder。
- `station` —— Semtech BasicStation 2.0.6（`components/basicstation/`），经 wss/TLS 连 LNS（如 TTN），信道平面由 LNS 下发。凭据/配置走 SPIFFS 独立文件（`tc.*` / `cups.*`）。

## SX1302 配置选项 (Kconfig)

在 `components/sx1302_hal/Kconfig`（`pio run -t menuconfig`）中可配置：

- `SX1302_SPI_HOST` — SPI 主机号（默认 3 = SPI3_HOST）
- `SX1302_PIN_SCLK / MOSI / MISO / CS` — 默认 4 / 6 / 5 / 7
- `SX1302_PIN_RESET` — 复位引脚（默认 15，-1 禁用）
- `SX1302_PIN_POWER_EN` — 使能引脚（当前置 -1；供电改由共用电源轨 GPIO3）
- `SX1302_SPI_FREQ_HZ` — SPI 频率（1–16 MHz，默认 8 MHz）

> 板级 GPIO（4G / 共用电源 / W5500 等）的真源在 `sdkconfig.defaults`；每板 `sdkconfig.esp32-s3-devkitc-1` 由 PlatformIO 重新生成，不要手改，也**切勿删除它来强制刷新**（不在 defaults 里的 menuconfig 改动会被重置）。

## 外部库许可

| 库 | 许可证 | 用途 |
|----|--------|------|
| Semtech SX1302 HAL v2.1.0 | BSD-3-Clause | LoRa 集中器硬件抽象 |
| Semtech Packet Forwarder | BSD-3-Clause | LoRaWAN UDP 数据包转发 |
| Semtech BasicStation 2.0.6 | BSD-3-Clause | LNS 协议栈（备用上行驱动） |
| parson | MIT | JSON 解析与序列化 |
| tinyMT32 | BSD-3-Clause | 伪随机数生成 |

## 参考上游

`components/sx1302_hal/` 与 `components/packet_forwarder/` 基于 Semtech 官方 [sx1302_hal](https://github.com/Lora-net/sx1302_hal) v2.1.0 适配，当前仓库未包含 `.upstream/` 目录。修改 HAL 或 packet forwarder 前，应与上游对应版本的文件比较，保持移植改动最小可审查。
