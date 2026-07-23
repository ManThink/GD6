# ESP32 串口烧录工具 (Standalone)

一个自包含、可离线的 **ESP32 WebSerial 串口烧录工具** + **固件管理后台**。基于
Espressif 官方 `esptool-js`，在桌面浏览器里通过 USB 串口烧录连接到本机的 ESP32
芯片（ESP32 / S2 / S3 / C3 / C6 / H2）。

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
   构建产物位于 `dist/<REGION>/*-full.bin`，上传时类型选择 **`full`**；其它文件按文件名自动
   识别为固件 / 文件系统 / 引导加载器 / 分区表 / OTA 数据，也可用下拉框手动切换。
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
   `auth` / `set gw`（与固件 `debug_cli` 协议一致）。需设备固件已含 debug 串口 CLI；建议
   同时烧录含 `global_conf.json` 的文件系统分区。
5. 烧录后可切到「串口监视器」标签查看设备输出，回车发送指令。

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


## 连接不上设备时

按住开发板 **BOOT** 键，再点一下 **EN/RST**，进入下载模式后重试。

