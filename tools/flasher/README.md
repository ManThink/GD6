# ESP32 串口烧录工具 (Standalone)

[简体中文](./README.md) | [English](./README.en.md) | [Windows 桌面端](../flasher-desktop/README.md) | [返回项目导航 / Project navigation](../../README.md)

一个自包含、可离线的 **ESP32 WebSerial 串口烧录工具** + **固件管理后台**。基于
Espressif 官方 `esptool-js`，在桌面浏览器里通过 USB 串口烧录连接到本机的 ESP32
芯片（ESP32 / S2 / S3 / C3 / C6 / H2）。

> ⚠️ 这是一个**产线 / 批量烧录工具**，用来烧录连在你电脑 USB 上的 ESP32 板子。
> 它与本仓库网关固件的"网络 OTA 自升级"无关，**不会**烧进网关、不占 SPIFFS。

## 浏览器要求

WebSerial 仅在**桌面版 Chrome / Edge / Opera** 中可用，且需：非隐私窗口、非内嵌
预览、在独立标签页打开。Firefox / Safari / 移动端不支持。

## 启动

```bash
python tools/flasher/server.py            # 默认 http://127.0.0.1:8000/
# 可选参数：
python tools/flasher/server.py --port 9000 --host 0.0.0.0 --store /path/to/images
```

打开浏览器访问 `http://127.0.0.1:8000/`。

## Docker 部署（远程服务器 / 局域网）

适合把工具跑在一台服务器上、局域网内多人访问。本目录已带 `Dockerfile` +
`docker-compose.yml` + `Caddyfile`：

```bash
cd tools/flasher
cp .env.example .env             # 把 FLASHER_HOST 改成服务器的局域网 IP（或主机名）
docker compose up -d             # 构建并启动 flasher + Caddy
# 浏览器打开 https://<FLASHER_HOST>/
```

> **必须设置 `FLASHER_HOST`**：浏览器用 IP 访问 HTTPS 时不发送 SNI，Caddy 若没有对应
> 的默认证书，握手会失败并报 `ERR_SSL_PROTOCOL_ERROR`。`.env` 里的 `FLASHER_HOST` 会让
> Caddy 为该 IP/主机名签发自签证书，并通过 `default_sni` 兜住无 SNI 的连接。不设则默认
> `localhost`，仅适合本机访问。

- **为什么带 HTTPS（Caddy 自签证书）**：WebSerial（浏览器串口烧录）只在**安全上下文**
  （`localhost` 或 HTTPS）可用。局域网用 `http://服务器IP` 访问时 WebSerial 会失效、**无法
  烧录**，所以 compose 里用 Caddy 以自签证书终结 HTTPS 反代到 `server.py`。
- 首次访问会有**浏览器证书告警**（自签证书所致），点「继续访问」即可——页面仍是安全上下文，
  烧录正常。要消除告警：把 Caddy 的根 CA（`caddy-data` 卷内 `/data/caddy/pki/authorities/local/root.crt`）
  导入客户端信任库，或在 `Caddyfile` 换成正式域名 + 证书。
- **数据持久化**：固件库与账号（`users.json`）存于具名卷 `flasher-data`（容器内 `/data`），重建
  容器不丢；首次启动自动创建默认管理员 **`admin` / `admin`**，请登录后立即改密。
- **端口**：对外只发布 `443`（及 `80`→跳转）；`server.py` 仅在 compose 内网监听，不直接暴露。
- 串口烧录在**浏览器侧**完成，容器**不需要** USB / 串口权限。
- ⚠️ **请勿暴露到公网或不可信网络**——登录与传输的安全边界仅针对受信任的局域网。

常用命令：`docker compose logs -f`（看日志）、`docker compose down`（停止，保留数据卷）、
`docker compose down -v`（连数据卷一起删除）。

## 登录与账号

工具启用了**多用户登录**，必须登录后才能列出/上传/删除固件或烧录。

- 首次运行 `server.py` 会自动创建默认管理员账号 **`admin` / `admin`**（控制台有提示）。
  请登录后立即在「管理后台 → 用户管理」中修改密码。
- 两种角色：
  - **admin**：管理用户 + 上传/删除固件 + 烧录 + 串口监视。
  - **operator**：仅可选择已有镜像烧录、查看串口；不能上传/删除固件，也无「管理后台」。
- 账号存储在 `tools/flasher/users.json`（密码经 pbkdf2-sha256 加盐哈希，**已 gitignore**）；
  可用 `--users PATH` 指定其它路径。
- 会话为内存态 Bearer token（12 小时过期），**重启 server.py 后需重新登录**。

> 安全边界：WebSerial 仅在 `localhost` / HTTPS 下可用，本工具实际只在本机运行，登录走本机
> HTTP 明文即可。**请勿把本服务暴露到不可信局域网。**

## 使用流程

1. **管理后台**（右上角「管理后台」或 `/admin.html`）：拖拽 / 点击上传 `.bin`。完整 Region
   构建产物按类型位于 `dist/full/`、`dist/firmware/`、`dist/spiffs/` 等目录；完整镜像
   上传时类型选择 **`full`**，其它文件按文件名自动识别为固件 / 文件系统 / 引导加载器 /
   分区表 / OTA 数据，也可用下拉框手动切换。
2. **烧录工具**（首页 `/`）：默认进入「完全烧录」，选择完整镜像后连接设备并开始烧录。完整
   镜像必须恰好为 **8MiB**，烧录计划固定使用 `0x0`、`8MB`，并强制擦除整片 Flash（包括 NVS
   与旧配置），界面不能关闭擦除或修改容量。
3. 若需保留原有逐分区更新方式，切换到「分区烧录」。点「刷新列表」后，每一行只列出**与该
   分区类型一致**的镜像（如 bootloader 行不会列出 `firmware.bin`）；可继续选择偏移、Flash
   容量和是否整片擦除。烧录完成后设备自动 `hard_reset` 重启。
   对 ESP32-S3 原生 USB Serial/JTAG，工具会在配置 GatewayID 前发送与 PlatformIO 等效的 RTS
   硬复位脉冲。
4. **（可选）烧录后写入 GatewayID**：两种烧录模式均保留原有 GatewayID 流程。勾选「烧录后
   写入 GatewayID」，填写 16 位 hex EUI 与设备
   Web 登录密码（出厂默认 `wifi!0804`）。烧录并复位后，工具在 **115200** 下自动发送
   `auth` / `set gw`（与固件 `debug_cli` 协议一致）。经 H1/UART0（GD6-Downloader）时，
   打开串口后会先释放 DTR 并脉冲 RTS，避免 USB-UART 自动复位把芯片留在下载模式；
   ESP32-S3 原生 USB-Serial-JTAG（VID `0x303A`）跳过该脉冲，以免 CDC 重新枚举。
   需设备固件已含 debug 串口 CLI；建议同时烧录含 `global_conf.json` 的文件系统分区。
5. 烧录后可切到「串口监视器」标签查看设备输出，回车发送指令。

### GD6 外部看门狗

- GD6 的 ESP32-S3 默认启用「GD6 外部看门狗喂狗」选项。烧录工具以 4Hz LEDC 驱动 GPIO39 的
  TPL5010 DONE 信号，因此在擦除和写入 Flash 的阻塞期间仍可独立持续运行。
- 非 ESP32-S3 芯片会自动跳过此功能；若其它 ESP32-S3 板卡也使用 GPIO39，请在烧录前手动取消勾选。
- 喂狗初始化失败时，工具不会开始擦除或写入。正常烧录成功、用户中止及仍可通信的烧录失败，都会执行
  喂狗清理和 hard reset。
- 浏览器崩溃、强制关闭页面或 USB 意外拔出时无法保证清理；请给设备断电重启后再烧录。
- 外部看门狗约 8 秒超时。波特率只影响 Stub 阶段的传输速度，不能替代喂狗。

## 分区烧录表

烧录表含 5 行，偏移地址默认对齐本仓库 `partitions.csv`（8 MB 双 OTA 布局）：

| 分区 | 偏移 | 说明 |
|---|---|---|
| 引导加载器 bootloader | `0x0` | ESP32-S3；连接后按芯片型号自动校正（ESP32/S2 为 `0x1000`） |
| 分区表 partition-table | `0x8000` | |
| OTA 数据 otadata | `0xf000` | |
| 固件 / App | `0x20000` | 对应 `ota_0` |
| 文件系统镜像 fs | `0x5A0000` | 对应 `storage`(spiffs) |

- **日常更新固件**：只给「固件 / App」选镜像即可，前三行（引导加载器 / 分区表 / OTA
  数据）默认关闭、无需重烧。
- **给空白 / 整片擦除后的芯片初烧**：把对应的 `bootloader.bin`、`partition-table.bin`、
  `ota_data_initial.bin`（PlatformIO 构建产物在 `.pio/build/<env>/` 下，分区表在
  `partition_table/` 子目录）上传到管理后台后，在这三行各自选中——选中镜像会自动启用该行，
  连同 App / fs 一次烧完。
- 任一行的偏移地址都可手动改；改了 `partitions.csv` 的布局后，记得同步 `app.js` 里 `ROWS`
  的默认偏移。

## 后端接口约定（server.py 已实现）

| 操作 | 请求 | 返回 |
|---|---|---|
| 列表 | `GET /api/firmware` | `[{name,type,size,mtime}]` |
| 下载 | `GET /api/firmware/<name>` | 原始 `.bin` 字节 |
| 上传 | `POST /api/firmware` | multipart 表单：`file` / `name` / `type`(`full`/`app`/`fs`/`bootloader`/`partition`/`otadata`) |
| 删除 | `DELETE /api/firmware/<name>` | — |
| 登录 | `POST /api/login` | `{username,password}` → `{token,user,role,expires_in}` |
| 当前用户 | `GET /api/me`（Bearer） | `{user,role}` |
| 登出 | `POST /api/logout`（Bearer） | 204 |
| 用户管理 | `GET/POST /api/users`、`PUT/DELETE /api/users/<name>`（admin） | — |

> 上述 `/api/firmware` 各操作均需 `Authorization: Bearer <token>`；上传/删除需 admin 角色。

镜像存放在 `tools/flasher/firmware_store/`（已 gitignore），每个镜像配一个
`<name>.type` 边车文件记录类型。

烧录工具也可通过 `?api=http://其它地址` 指向另一台实现了上述契约的服务器。

## 烧录引擎

`esptool-js@0.5.7` 已内置在 `vendor/esptool-js.bundle.js`，**离线可用**，无需联网。

## 连接不上设备时

按住开发板 **BOOT** 键，再点一下 **EN/RST**，进入下载模式后重试。

如果是在浏览器崩溃、强制关闭页面或 USB 意外拔出后重试 GD6，请先给设备断电重启，再重新进入下载模式。

## 测试

从仓库根目录运行：

```powershell
node --test tools/flasher/test_flash_plan.mjs tools/flasher/test_full_image_selection.mjs tools/flasher/test_full_mode_integration.mjs tools/flasher/test_image_types.mjs tools/flasher/test_reset.mjs tools/flasher/test_app_reset_integration.mjs tools/flasher/test_tpl5010_feed.mjs tools/flasher/test_app_watchdog_integration.mjs tools/flasher/test_gateway_id_uart0.mjs
node --check tools/flasher/app.js
node --check tools/flasher/admin.js
node --check tools/flasher/flash-plan.mjs
node --check tools/flasher/full-image-selection.mjs
node --check tools/flasher/image-types.mjs
node --check tools/flasher/tpl5010-feed.mjs
python -m unittest scripts.test_build_regions -v

cd tools/flasher
python -m unittest test_server test_auth -v
```

WebSerial 真机烧录需在桌面浏览器 + 实体 ESP32 上人工验收。
