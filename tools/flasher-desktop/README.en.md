# GD6 Flasher Desktop for Windows (Offline Portable)

[简体中文](./README.md) | [English](./README.en.md) | [Illustrated Manual (Markdown)](./MANUAL.en.md) | [Word Manual (.docx)](../../docs/GD6_Flasher_Desktop_User_Manual_EN.docx) | [Web Flasher](../flasher/README.md) | [Back to project navigation](../../README.md)

A pure-offline **Electron** desktop serial flasher for Windows that reuses the shared flashing core in [tools/flasher/](../flasher/) (`esptool-js@0.5.7`, GD6 TPL5010 external watchdog hardware feeding, PlatformIO-equivalent hard reset, post-flash GatewayID provisioning, serial monitor, and bilingual UI) — **no browser, no Python, no backend server, no login, and no internet connection required**.

## Key Features

- **Native Windows COM port picker**: Enumerates active Windows COM ports with friendly device descriptions and chip hints (`ESP32-S3 USB-JTAG`, `CH340`, `CP210x`, `FTDI`), and refreshes automatically on USB plug/unplug via Windows `WM_DEVICECHANGE`.
- **Local offline firmware workflow**:
  - Click **Choose folder…** to scan a local firmware directory such as `dist/` (recursively scans `full/`, `firmware/`, `spiffs/`, `bootloader/`, `partition-table/`, `otadata/` or flat folders), automatically categorizing images and sorting newest versions first.
  - Browse or drag-and-drop individual `.bin` files directly in both Full Image mode and every Partition row.
- **Full GD6 hardware parity**:
  - Full image flashing (exact 8MiB validation, forced full-chip erase, `0x0`, `8MB`) and 5-row partition flashing.
  - Default-on **Feed GD6 external watchdog** (ESP32-S3 GPIO39 LEDC 4Hz hardware PWM) with safe cleanup on completion, abort, and failure.
  - Optional **Write GatewayID after flash** over debug CLI (supports both ESP32-S3 native USB-Serial-JTAG and GD6-Downloader UART0).
  - Built-in serial monitor with configurable baud rate and line send.
- **Portable Windows distribution**: Packages into a standalone double-click `GD6-Flasher-<version>-win-x64-portable.exe` plus a ready-to-run `win-unpacked/` folder.

## Usage

1. Run `release/GD6-Flasher-<version>-win-x64-portable.exe` (or `release/win-unpacked/GD6 Flasher.exe`).
2. Connect the GD6 gateway via USB, choose its `COMx` port in **01 Connect device**, and click **Connect**.
3. In **03 Flash images**, click **Choose folder…** to load `dist/` (or click **Browse .bin…** / drag and drop a `.bin` file directly).
4. Optionally enable **Write GatewayID after flash** and enter the 16-hex EUI and device password (factory default: `wifi!0804`).
5. Click **Flash**. Switch to **Serial monitor** afterward to inspect boot output.

## Development & Packaging (Windows)

Requirements: Node.js 20+ (verified with Node 22 / npm 10).

```powershell
cd tools/flasher-desktop

# 1. Install build dependencies (internet required only at build time)
npm install

# 2. Run in development mode
npm start

# 3. Run unit/integration tests and Electron smoke test
npm test
npm run smoke

# 4. Build Windows x64 portable .exe and unpacked directory (output in release/)
npm run build:win
```

Build outputs are placed in `tools/flasher-desktop/release/` (gitignored):

- `GD6-Flasher-<version>-win-x64-portable.exe` — single-file portable executable.
- `win-unpacked/GD6 Flasher.exe` — unpacked portable directory with instant launch.

> On Windows machines without Developer Mode or Administrator privileges, if `electron-builder` fails while extracting `winCodeSign` symlinks, enable Windows Developer Mode or pass `-c.win.signAndEditExecutable=false`.
