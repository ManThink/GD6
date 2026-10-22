# GD6 Web Console

[简体中文](./README.md) | [English](./README.en.md) | [返回项目导航 / Project navigation](../README.md)

## Local Validation on Windows

Run the following commands in PowerShell from the repository root:

```powershell
npm.cmd --prefix frontend test
npm.cmd --prefix frontend run typecheck
npm.cmd --prefix frontend run build
npm.cmd --prefix frontend run test:e2e
```

For a development preview, run `npm.cmd --prefix frontend run dev -- --host 127.0.0.1 --port 4173`, then open `http://127.0.0.1:4173`. The Playwright API fixture intercepts `/api/` requests only during tests; production code has no mock branch.

The 4G UART operating baud rate is fixed at 921600 by the firmware Kconfig (bring-up starts at 115200, then climbs). It is not configurable through REST or the console.

## Page Routes

The console contains 12 hash routes:

- `#/overview`: Overview
- `#/lns`: LoRaWAN NS
- `#/radio`: Radio Parameters
- `#/netstatus`: Network Status
- `#/ethernet`: Ethernet
- `#/wifi`: Wi-Fi
- `#/cellular`: Cellular
- `#/logs`: System Logs
- `#/firmware`: Firmware Upgrade
- `#/files`: File System
- `#/users`: User Management
- `#/remote`: Remote Configuration

## Firmware Deployment Contract

`npm.cmd --prefix frontend run build` clears and rebuilds `data/web`. The deployment directory must contain exactly three files: `index.html`, `app.js`, and `style.css`. Each file must be smaller than 1 MiB. The HTML must reference exactly one `/app.js` script and one `/style.css` stylesheet, without query parameters.

After replacing the device's `web/` files, press `Ctrl+F5` in the browser to force a refresh and prevent stale HTML, JavaScript, or CSS from being mixed with the new version.

## Physical Device Acceptance

Automated browser tests are not a substitute for acceptance testing on a physical GD6. Without a connected device, the following items remain to be verified: login with the real password and `/api/status` polling; one harmless configuration save and restore; one test-file upload outside the `web/` directory; and OTA upload plus restart/rollback using only an approved firmware image.
