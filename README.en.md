# GD6

[简体中文](./README.zh-CN.md) | [English](./README.en.md) | [返回项目导航 / Project navigation](README.md)

An ESP32-S3-based LoRaWAN gateway that runs the Semtech packet forwarder, with optional BasicStation support, and uses an SX1302 concentrator with dual SX1250 RF front ends. W5500 SPI Ethernet is the primary uplink, while optional 4G cellular (UART PPP) and WiFi STA links provide automatic failover. The gateway also provides a WiFi Soft-AP configuration fallback and a full-featured web management interface and REST API.

The build stack is **PlatformIO + ESP-IDF** (`framework = espidf`, with the platform pinned to `espressif32 @ 6.13.0`, corresponding to IDF 5.5), targeting the `esp32-s3-devkitc-1` board.

## Quick Navigation

| What you want to do | Start here |
| --- | --- |
| Find hardware design, parts, and pin assignments | [Hardware project](./hardware/GD61x.eprj2), [BOM](./hardware/BOM_GD61x_V1.8.xls), [hardware specifications](#hardware-specifications) |
| Build firmware or select a LoRaWAN region | [Building and flashing](#building-and-flashing), [regional templates](./data/regions/), [build script](./scripts/build_regions.py) |
| Flash a device from a browser | [Serial flasher guide](./tools/flasher/README.en.md) |
| Flash offline with the Windows desktop app | [Desktop flasher guide](./tools/flasher-desktop/README.en.md), [Illustrated Manual (Markdown)](./tools/flasher-desktop/MANUAL.en.md), [Word Manual (.docx)](./docs/GD6_Flasher_Desktop_User_Manual_EN.docx) |
| Modify the web console or run frontend tests | [Frontend guide](./frontend/README.en.md), [feature pages](./frontend/src/features/), [UI translations](./frontend/src/i18n/) |
| Integrate remote configuration over MQTT | [Full integration protocol](./docs/mqtt-remote-config-protocol.en.md) |
| Find REST APIs or configuration files | [Configuration](#configuration), [default configuration directory](./data/) |
| Explore firmware and components | [Directory structure](#directory-structure), [startup sequence](#startup-sequence), [firmware source](./src/), [components](./components/) |

## Hardware Specifications

| Item | Description |
|------|-------------|
| **MCU** | ESP32-S3 (ESP32-S3-DevKitC-1, WROOM-1 N8R8) |
| **Flash** | 8 MB, **QIO (quad-line) @ 80 MHz** |
| **PSRAM** | 8 MB Octal PSRAM @ 80 MHz |
| **Ethernet** | W5500 SPI Ethernet controller (SPI2_HOST) — primary uplink |
| **LoRa concentrator** | Semtech SX1302 with dual SX1250 RF front ends (SPI3_HOST) |
| **Cellular** | 4G module (A7670C series), UART PPP dial-up — backup uplink |
| **WiFi** | Built into the ESP32-S3, Soft-AP (configuration fallback) + STA (backup uplink) |

> The WROOM-1 uses quad-line flash. `sdkconfig.defaults` explicitly disables octal flash (`CONFIG_ESPTOOLPY_OCT_FLASH=n`); otherwise, a bootloader configured for OPI access will repeatedly reset while reading quad-line flash.

### W5500 Ethernet Pins (SPI2_HOST, `src/ethernet_w5500.h`)

| Signal | GPIO |
|--------|------|
| MISO | 12 |
| MOSI | 11 |
| SCLK | 13 |
| CS   | 10 |
| INT  | 14 |
| RST  | 21 |
| PWR (power control) | 47 |

The SPI clock runs at 20 MHz.

### SX1302 LoRa Concentrator Pins (SPI3_HOST, `components/sx1302_hal/Kconfig`)

| Signal | GPIO |
|--------|------|
| MISO | 5 |
| MOSI | 6 |
| SCLK | 4 |
| CS | 7 |
| RESET | 15 |
| POWER_EN | **-1 (disabled)** |

The SPI clock runs at 8 MHz and is configurable from 1 to 16 MHz. The SX1302's own POWER_EN is disabled; RF power is controlled through the shared power rail described below.

### Shared and Board-Control Pins

| Signal | GPIO | Description |
|--------|------|-------------|
| Shared peripheral power enable | 3 | Shared LoRa + 4G power rail, active high; cold-powered once at startup by `src/periph_power.c` |
| 4G UART TX / RX | 17 / 18 | UART1 |
| 4G UART MCU RTS / MCU CTS | 16 / 8 | Same-name to modem RTS (input) / modem CTS (output); start at 115200 2-wire, switch to 921600 immediately after AT+IPR, then HW flow control |
| 4G module reset | 42 | |
| Status LED | 9 | Active high (`src/status_led.c`) |
| External watchdog feed | 39 | The watchdog is fed whenever the status LED turns on |
| Factory-reset button | 48 | Active low; triggered by a long press |

## Features

- **LoRa packet forwarding**: Runs the standard Semtech UDP packet forwarder with uplink, downlink, and JiT downlink scheduling; it can also switch to **BasicStation** with the LNS/WSS protocol stack.
- **Multi-uplink failover** (`src/net_route_mgr.c`): Ethernet, 4G PPP, and WiFi STA links. Ethernet has the highest priority by default; the gateway automatically falls back on failure and switches back after recovery.
- **W5500 Ethernet**: DHCP and static-IP modes, plus SNTP time synchronization. The default servers start with `ntp.aliyun.com` and can be changed in the console.
- **4G cellular** (`src/cellular_4g.c`): UART PPP dial-up (start at 115200 2-wire, then hardware flow control and 921600) with a non-blocking background supervisor. SIM, registration, signal, and operator status are queried through AT commands.
- **WiFi**: Soft-AP configuration fallback, STA uplink, and scanning.
- **Web management interface + REST API**: Ethernet, WiFi, LoRa, 4G, and time-sync configuration; real-time status; logs; file system; firmware upgrades; and user management.
- **MQTT bridge** (`src/mqtt_bridge.c`): Bidirectional UDP-to-MQTT bridge with an independent TLS connection.
- **Remote MQTT configuration channel** (`src/remote_config.c`): A separate MQTT connection, fully isolated from the bridge, that supports remote configuration reads and writes and restart requests. RPC authentication uses the device login password.
- **Firmware OTA** (`src/ota_update.c`): Upload firmware through the web interface, validate it (magic/SHA256), write it to the standby OTA slot, switch the boot partition, and restart using dual A/B partitions.
- **Persistent configuration**: All configuration is stored as JSON in the SPIFFS partition and survives restarts.
- **Login authentication** (`src/auth.c`): Password stored in NVS plus tokens, shared by REST and the remote MQTT channel.
- **Factory reset, status LED, and external watchdog**: See the dedicated section below.

## Directory Structure

```text
├── README.md                      # Bilingual documentation entry point and task navigation
├── README.zh-CN.md / README.en.md  # Chinese / English project guide
├── docs/                          # Full MQTT remote-configuration protocol (ZH/EN)
├── hardware/GD61x.eprj2            # Hardware design project
├── hardware/BOM_GD61x_V1.8.xls     # Gateway bill of materials
├── hardware/BOM_GD6-Downloader_V1.2.xls  # Downloader bill of materials
├── GD6.png                        # Hardware image
├── src/                           # Main application code (strict -Wall)
│   ├── main.c                     # Entry point with six startup phases (phase 0–5)
│   ├── ethernet_w5500.c/h         # W5500 SPI Ethernet driver
│   ├── cellular_4g.c/h            # 4G module UART PPP dial-up
│   ├── net_route_mgr.c/h          # Ethernet/4G/WiFi failover routing
│   ├── wifi_ap.c/h                # WiFi Soft-AP + STA
│   ├── web_server.c/h             # HTTP REST API + static-file service
│   ├── config_rpc.c/h             # Configuration core (parse → validate → persist → apply)
│   ├── auth.c/h                   # Login password + token
│   ├── mqtt_bridge.c/h            # UDP-to-MQTT bridge
│   ├── remote_config.c/h          # Remote MQTT configuration RPC channel
│   ├── ota_update.c/h             # Firmware OTA
│   ├── sys_log.c/h                # In-memory ring log (/api/logs)
│   ├── uplink_driver.c/h          # pktfwd/station uplink driver selection
│   ├── periph_power.c/h           # Shared peripheral power enable
│   ├── status_led.c/h             # Status LED + external watchdog feed
│   ├── factory_reset.c/h          # Button-triggered factory reset
│   ├── fault_alarm.c/h            # Fault alarms
│   └── sx1302_selftest.c/h        # SX1302 hardware reset + self-test
├── components/
│   ├── packet_forwarder/          # Semtech lora_pkt_fwd (ESP32 adaptations + parson + tinymt32)
│   ├── sx1302_hal/                # SX1302 HAL (Semtech v2.1.0 port, spidev → esp spi_master)
│   ├── basicstation/              # Semtech BasicStation 2.0.6 (alternative uplink driver)
│   └── esp_modem/                 # 4G PPP module component
├── frontend/                      # Web UI source (Vite); build output goes to data/web/
│   ├── src/features/              # Feature pages and their tests
│   ├── src/api/                   # Gateway API access
│   ├── src/i18n/                  # UI internationalization
│   ├── e2e/                       # Browser end-to-end tests
│   └── README.md / README.en.md   # Frontend development and validation guides (ZH/EN)
├── data/                          # SPIFFS file-system image (flashed with uploadfs)
│   ├── web/                       # Web UI static files (build output)
│   ├── global_conf.json           # Active SX1302 radio + gateway configuration
│   ├── regions/                   # global_conf copies for each LoRaWAN region
│   ├── eth_config.json            # Ethernet configuration
│   ├── wifi_ap.json               # WiFi AP/STA configuration
│   ├── cellular_config.json       # 4G configuration
│   ├── mqtt_bridge_config.json    # MQTT bridge configuration
│   ├── remote_config.json         # Remote-configuration channel settings
│   └── ntp_config.json            # NTP server list
├── scripts/
│   ├── embed_defaults_copy.py     # Copies default data/ configs to .embed_gen/ for embedding at build time
│   ├── build_regions.py           # Builds firmware + SPIFFS images by region
│   ├── version_cmake_pre.py / version_cmake_sync.py  # Firmware version synchronization
│   └── test_*.py                  # Regional build and firmware regression tests
├── tools/flasher/                 # Standalone WebSerial flasher, firmware management, deployment, tests (ZH/EN guide)
├── include/                       # Reserved project headers; currently contains only template documentation
├── lib/                           # Reserved private libraries; currently contains only template documentation
├── version.txt                    # Firmware version
├── partitions.csv                 # Custom dual-OTA partition table
├── platformio.ini                 # PlatformIO configuration
├── sdkconfig.defaults             # Source of truth for SDK configuration (flash/PSRAM/board GPIO, etc.)
└── CMakeLists.txt                 # Top-level CMake file (project(GD6))
```

## Building and Flashing

### Prerequisites

- [PlatformIO IDE](https://platformio.org/install), available as a VS Code extension, or PlatformIO Core CLI
- An ESP32-S3 development board

### Build the Firmware

```bash
pio run                          # Build firmware
pio run --target upload          # Flash firmware
pio run --target uploadfs        # Flash the SPIFFS image from data/
pio device monitor               # Serial monitor (115200)
pio run --target menuconfig      # Configure SX1302 pins / SPI
pio run --target clean           # Clean build/
```

### Multi-Region Builds (LoRaWAN Regional Standards)

The application code is frequency-band independent. Regional differences are defined in `global_conf.json`, which is stored in SPIFFS and embedded in firmware as the factory-reset default.
Regional templates are stored in `data/regions/` for AS923, EU868, US915, AU915, CN470, KR920, and IN865.

```bash
# List available regions and radio center frequencies
python scripts/build_regions.py --list

# Set a region as the daily development default (overwrites data/global_conf.json)
python scripts/build_regions.py --activate EU868
pio run && pio run -t uploadfs

# Build firmware + SPIFFS for every region (outputs grouped by type under dist/full/, dist/firmware/, etc.)
python scripts/build_regions.py

# Build selected regions only
python scripts/build_regions.py EU868 US915 AS923

# Rebuild SPIFFS only, without recompiling firmware (faster after conf changes)
python scripts/build_regions.py --fs-only AS923
```

Example output names, using the version from `version.txt`:

| File | Description | Flash Offset |
|------|-------------|--------------|
| `dist/full/GD6-<ver>-<REGION>-full.bin` | Complete 8 MiB (8,388,608-byte) flash image | `0x0` |
| `dist/firmware/GD6-<ver>-<REGION>-firmware.bin` | Application, including the embedded factory config for the region | `0x20000` |
| `dist/spiffs/GD6-<ver>-<REGION>-spiffs.bin` | SPIFFS image, including `global_conf.json` and other files | `0x5A0000` |
| `dist/bootloader/`, `dist/partition-table/`, `dist/otadata/` | Auxiliary images copied when available for initial flashing | See the flasher README |
| `dist/global_conf/GD6-<ver>-<REGION>-global_conf.json` | Copy of the configuration used for the build | — |
| `dist/build_info/GD6-<ver>-<REGION>-build_info.json` | Build metadata and offset table | — |

The complete image is intended for initial whole-chip flashing. First run `python -m esptool --chip esp32s3 erase_flash` to erase the entire flash, then run `python -m esptool --chip esp32s3 write_flash 0x0 GD6-<ver>-<REGION>-full.bin`. This overwrites every partition and all device data; back up any data you need to retain.

> **Note**: The RF front-end hardware must match the target band; 868, 915, and 470 MHz modules are not interchangeable.
> After the script completes, it automatically restores the pre-build `data/global_conf.json`.

### Build the Frontend

The frontend source is in `frontend/`. Its build output is written to `data/web/{index.html, app.js, style.css}` and then flashed into SPIFFS with `uploadfs`. **Do not edit `data/web/*` directly**; those files are generated.

```bash
cd frontend && npm install        # First-time setup
cd frontend && npm run build      # Generate data/web/
pio run --target uploadfs         # Flash to SPIFFS
cd frontend && npm run dev        # Local dev server (/api/* is forwarded to the target gateway by the Vite proxy)
```

## Startup Sequence

`app_main()` in `src/main.c` follows a strict sequence. Later phases tolerate non-fatal failures in earlier phases so that the device can always enter recovery mode through the WiFi AP:

| Phase | Action |
|-------|--------|
| **Phase 0** | Initialize NVS, `esp_netif_init`, and the default event loop; make the status LED and factory-reset button available as early as possible |
| **Phase 1** | Mount SPIFFS with partition label `storage`; a mount failure disables the web server and packet forwarder |
| **Phase 2** | Start the WiFi Soft-AP asynchronously without blocking |
| **Phase 3** | Start `net_route_mgr`, then W5500 Ethernet (wait for DHCP), then non-blocking 4G PPP; the route manager handles failover, and the first link to obtain an IP address triggers SNTP |
| **Phase 4** | Start HTTPD (REST API + static files) and the remote MQTT configuration channel |
| **Phase 5** | Run the SX1302 self-test, then start the packet forwarder or BasicStation according to `uplink_driver` in `global_conf.json` |

## Configuration

### Web Management Interface

After the device starts, open it in a browser:

- **Ethernet**: `http://<device-IP>`, assigned by the router through DHCP
- **WiFi AP**: `http://192.168.4.1`; with the default Gateway ID `5a53012a00000288`, connect to the `GD6-5A53012A00000288` access point

The Soft-AP SSID is normally derived from `gateway_conf.gateway_ID` in `/spiffs/global_conf.json` and formatted as `GD6-{UPPERCASE_GATEWAY_ID}`. It falls back to `LGW-Config` only when the Gateway ID is missing or invalid. The DHCP hostname on Ethernet, Wi-Fi STA, and 4G uses the same SSID instead of the IDF default `espressif`.

Pages include System Overview, Ethernet, WiFi, LNS/LoRa Server, Band and Radio, 4G, Remote MQTT Configuration, Logs, Firmware Upgrade, File System, and User Management.

### REST API

| Method | Path | Description |
|--------|------|-------------|
| GET | `/api/status` | System, network, LoRa, and SPIFFS status |
| GET | `/api/device/info` | Public device info (no auth): model, Gateway ID, MAC, firmware version, build date, chip model, region, uplink driver, uptime, and SDK version |
| POST | `/api/login` · `/api/logout` | Log in / log out |
| PUT | `/api/password` | Change the login password |
| GET | `/api/auth/state` | Query authentication state |
| GET/PUT | `/api/ethernet` | Ethernet configuration |
| GET/PUT | `/api/ntp` | NTP servers (up to 3; time zone is read-only and fixed at CST-8) |
| POST | `/api/ethernet/power` | Ethernet power control |
| GET/PUT | `/api/wifi` · GET `/api/wifi/scan` | WiFi configuration / scan |
| GET/PUT | `/api/lora` | LoRa gateway configuration; PUT live-restarts pkt_fwd |
| GET/PUT · GET | `/api/cellular` · `/api/cellular/status` | 4G configuration / live status |
| GET/PUT · GET · POST | `/api/wireguard` · `/api/wireguard/status` · `/api/wireguard/keygen` | WireGuard VPN configuration / live status / keypair generation (split & `0.0.0.0/0` full tunnel, automatic uplink roaming) |
| GET/PUT · GET · POST/DELETE | `/api/mqtt_bridge{,/status,/cert}` | MQTT bridge configuration / status / certificate |
| GET/PUT · GET · POST/DELETE | `/api/remote_config{,/status,/cert}` | Remote-configuration channel settings / status / certificate |
| GET | `/api/station` | BasicStation status |
| GET · DELETE · GET | `/api/logs` · `/api/logs/download` | Incremental logs / clear / download |
| GET · POST | `/api/fs` · `/api/fs/upload` | File list / upload |
| GET · POST | `/api/firmware` · `/api/firmware/upload` | Firmware information / OTA upload |
| POST | `/api/restart` | Restart the LoRa service or the entire system |

### SPIFFS Configuration Files

| File | Description |
|------|-------------|
| `/spiffs/global_conf.json` | SX1302 radio parameters and complete gateway configuration, including `uplink_driver` selection |
| `/spiffs/eth_config.json` | Ethernet DHCP / static IP |
| `/spiffs/ntp_config.json` | NTP server list; factory defaults are used when the file is missing |
| `/spiffs/wifi_ap.json` | WiFi AP (password/channel/maximum connections) + STA uplink; does not contain the AP SSID |
| `/spiffs/cellular_config.json` | 4G APN / credentials / priority |
| `/spiffs/mqtt_bridge_config.json` | MQTT bridge broker / account / TLS / topic |
| `/spiffs/remote_config.json` | Remote-configuration channel broker / account / TLS / topic |

## Default Configuration

| Parameter | Default |
|-----------|---------|
| Gateway ID | `5a53012a00000288` |
| Model / band | `GDI618` / `AS923` |
| LoRa Server | `thinklink.manthink.cn:1770`, same port for uplink and downlink |
| Uplink driver | `pktfwd`, switchable to `station` |
| radio_0 / radio_1 center frequencies | 923.6 MHz / 924.4 MHz |
| WiFi AP SSID / password / IP | `GD6-5A53012A00000288` / `lgw12345678` / `192.168.4.1` |
| DHCP hostname | Same as the Soft-AP SSID (default `GD6-5A53012A00000288`) |
| SX1302 SPI frequency | 8 MHz, configurable from 1 to 16 MHz |

> After changing defaults under `data/`, run `uploadfs`. These JSON files are also the restoration targets for factory reset and are embedded in the firmware.

## Partition Table (8 MB, Dual OTA)

| Partition | Type | Offset | Size | Description |
|-----------|------|--------|------|-------------|
| nvs | data/nvs | 0x9000 | 24 KB | Non-volatile storage |
| otadata | data/ota | 0xF000 | 8 KB | OTA boot-slot record |
| phy_init | data/phy | 0x11000 | 4 KB | PHY initialization data |
| ota_0 | app | 0x20000 | 2.75 MB | Firmware slot A |
| ota_1 | app | 0x2E0000 | 2.75 MB | Firmware slot B |
| storage | data/spiffs | 0x5A0000 | 2.375 MB | Web UI + configuration files |

The table fills exactly 8 MB. The bootloader starts from `ota_0` by default; firmware larger than 2.75 MB requires a revised partition table.

## Firmware OTA

`/api/firmware/upload` writes new firmware to the **standby** OTA slot returned by `esp_ota_get_next_update_partition`. After `esp_ota_end` validates the image magic and SHA256, `esp_ota_set_boot_partition` switches the boot partition and restarts the device, providing an A/B dual-slot upgrade.

## Factory Reset, Status LED, and External Watchdog

- **Factory reset** (`src/factory_reset.c`): GPIO48 is active low and triggers after a long press. Reset restores the six default configuration JSON files embedded in the firmware to `/spiffs/*.json`, clears the NVS login password to restore the default, preserves `/spiffs/web/*`, and restarts.
- **Status LED** (`src/status_led.c`): GPIO9 is active high. During normal operation, it provides a one-second-on/one-second-off heartbeat.
- **External watchdog**: GPIO39 receives a watchdog-feed pulse whenever the status LED turns on.

## Uplink Drivers: pkt_fwd vs BasicStation

The `uplink_driver` field in `global_conf.json` selects the phase 5 driver that owns the SX1302. The two drivers are mutually exclusive because the same RF front end cannot have two controllers:

- `pktfwd` (default) — Semtech UDP packet forwarder.
- `station` — Semtech BasicStation 2.0.6 in `components/basicstation/`, connected to an LNS such as TTN over WSS/TLS. The LNS supplies the channel plan. Credentials and configuration use separate SPIFFS files named `tc.*` and `cups.*`.

## SX1302 Configuration Options (Kconfig)

The following options are available in `components/sx1302_hal/Kconfig` through `pio run -t menuconfig`:

- `SX1302_SPI_HOST` — SPI host number, default 3 = SPI3_HOST
- `SX1302_PIN_SCLK / MOSI / MISO / CS` — defaults 4 / 6 / 5 / 7
- `SX1302_PIN_RESET` — reset pin, default 15; -1 disables it
- `SX1302_PIN_POWER_EN` — enable pin, currently set to -1 because power is controlled through the shared GPIO3 rail
- `SX1302_SPI_FREQ_HZ` — SPI frequency, 1–16 MHz; default 8 MHz

> The source of truth for board GPIO settings, including 4G, shared power, and W5500, is `sdkconfig.defaults`. PlatformIO regenerates the per-board `sdkconfig.esp32-s3-devkitc-1`; do not edit it manually, and **never delete it to force a refresh**, because menuconfig changes that are not present in defaults will be reset.

## Third-Party Licenses

| Library | License | Purpose |
|---------|---------|---------|
| Semtech SX1302 HAL v2.1.0 | BSD-3-Clause | LoRa concentrator hardware abstraction |
| Semtech Packet Forwarder | BSD-3-Clause | LoRaWAN UDP packet forwarding |
| Semtech BasicStation 2.0.6 | BSD-3-Clause | LNS protocol stack and alternative uplink driver |
| parson | MIT | JSON parsing and serialization |
| tinyMT32 | BSD-3-Clause | Pseudorandom number generation |

## Upstream References

`components/sx1302_hal/` and `components/packet_forwarder/` are based on Semtech's official [sx1302_hal](https://github.com/Lora-net/sx1302_hal) v2.1.0. This repository does not include an `.upstream/` directory. Before changing the HAL or packet forwarder, compare the corresponding files from the matching upstream version so that porting changes remain minimal and reviewable.
