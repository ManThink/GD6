# GD6 Flasher Windows 桌面端（离线便携版）

[简体中文](./README.md) | [English](./README.en.md) | [图文说明书 (Markdown)](./MANUAL.md) | [Word 说明书 (.docx)](../../docs/GD6_Flasher桌面端使用说明书.docx) | [Web 版烧录工具](../flasher/README.md) | [返回项目导航 / Project navigation](../../README.md)

基于 **Electron** 的纯本地离线 Windows 串口烧录桌面应用，直接复用 [tools/flasher/](../flasher/) 的全部烧录核心（`esptool-js@0.5.7`、GD6 TPL5010 外部看门狗喂狗、PlatformIO 等效硬复位、烧录后写入 GatewayID、串口监视器与中英双语界面），**无需浏览器、无需 Python、无需启动后台服务、无需登录账号、无需联网**。

## 核心特性

- **真实 Windows COM 口下拉列表**：自动枚举本机活动串口（显示 `COMx`、设备名称及 `ESP32-S3 USB-JTAG` / `CH340` / `CP210x` / `FTDI` 芯片提示），监听 Windows `WM_DEVICECHANGE` 实现 USB 插拔自动刷新。
- **纯本地离线固件工作流**：
  - 点击「选择固件目录…」可一键加载本仓库 `dist/`（支持自动递归扫描 `full/`、`firmware/`、`spiffs/`、`bootloader/`、`partition-table/`、`otadata/` 等子目录）或任意扁平 `.bin` 文件夹，自动归类并按版本号降序排列。
  - 完全烧录与分区烧录的每一行均支持**直接浏览本地 `.bin`** 或**拖拽 `.bin` 文件到界面**。
- **完整保留 GD6 硬件特性**：
  - 默认「完全烧录」模式（严格校验 8MiB 完整镜像，强制整片擦除、`0x0`、`8MB`）；支持切换 5 行「分区烧录」。
  - 默认勾选「GD6 外部看门狗喂狗」（ESP32-S3 GPIO39 LEDC 4Hz 硬件喂狗），并在复位与异常中止路径下安全清理。
  - 支持「烧录后写入 GatewayID」（兼容 ESP32-S3 原生 USB-Serial-JTAG 与 GD6-Downloader UART0）。
  - 内置串口监视器（可切波特率、回车发送调试命令）。
- **免安装便携交付**：可打包为单个可双击运行的 Windows `.exe`（`GD6-Flasher-<version>-win-x64-portable.exe`）与免安装解压目录（`win-unpacked/`）。

## 使用方式（便携版）

1. 双击运行打包生成的 `release/GD6-Flasher-<version>-win-x64-portable.exe`（或 `release/win-unpacked/GD6 Flasher.exe`）。
2. 将 GD6 网关通过 USB 连接到电脑，在「01 连接设备」下拉框中选择对应的 `COMx` 口，点击「连接设备」。
3. 在「03 镜像烧录」中点击「选择固件目录…」选中 `dist/`（或直接点击「浏览 .bin…」/ 拖拽 `.bin` 文件到窗口）。
4. 如需同时写入 EUI，勾选「烧录后写入 GatewayID」并填入 16 位 hex GatewayID 与设备密码（出厂默认 `wifi!0804`）。
5. 点击「开始烧录」，完成后可在下方切到「串口监视器」查看启动日志。

> 如果设备无法进入下载模式：按住 **BOOT** 键再轻按一下 **EN/RST** 后重试连接。

## 开发与打包（Windows）

环境要求：Node.js 20+（本仓库已验证 Node 22 / npm 10）。

```powershell
cd tools/flasher-desktop

# 1. 安装开发依赖（electron + electron-builder；仅构建期需要联网）
npm install

# 2. 开发模式直接启动桌面端
npm start

# 3. 运行单元 / 集成测试与 Electron 冒烟测试
npm test
npm run smoke

# 4. 打包 Windows x64 便携版 .exe 与免安装目录（输出至 release/）
npm run build:win
```

打包产物位于 `tools/flasher-desktop/release/`（已加入 `.gitignore`）：

- `GD6-Flasher-<version>-win-x64-portable.exe`：单文件便携版，拷贝到任意 Windows 10/11 电脑双击即用。
- `win-unpacked/GD6 Flasher.exe`：免解压目录版，启动更快。

> 若在未开启「Windows 开发者模式」且非管理员权限的机器上执行 `npm run build:win` 遇到 `winCodeSign` 符号链接报错，可开启 Windows 开发者模式，或以 `npx electron-builder --win portable dir --x64 -c.win.signAndEditExecutable=false` 跳过可执行文件资源编辑步骤。
