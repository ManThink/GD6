# ESP32 Serial Flasher (Standalone)

A self-contained, offline-capable **ESP32 WebSerial flasher** with a **firmware management console**. It is based on Espressif's official `esptool-js` and flashes locally connected ESP32 chips (ESP32 / S2 / S3 / C3 / C6 / H2) over USB serial from a desktop browser.

## Browser Requirements

WebSerial is available only in desktop versions of **Chrome, Edge, and Opera**. Use a non-private window, do not use an embedded preview, and open the tool in a standalone tab. Firefox, Safari, and mobile browsers are not supported.

## Start

```bash
python tools/flasher/server.py            # Default: http://127.0.0.1:8000/
# Optional parameters:
python tools/flasher/server.py --port 9000 --host 0.0.0.0 --store /path/to/images
```

Open `http://127.0.0.1:8000/` in the browser.

## Docker Deployment (Remote Server / LAN)

Use this mode to run the tool on a server for multiple users on a LAN. This directory includes a `Dockerfile`, `docker-compose.yml`, and `Caddyfile`:

```bash
cd tools/flasher
cp .env.example .env             # Set FLASHER_HOST to the server's LAN IP address or hostname
docker compose up -d             # Build and start the flasher + Caddy
# Open https://<FLASHER_HOST>/ in the browser
```

> **You must set `FLASHER_HOST`:** Browsers do not send SNI when accessing HTTPS by IP address. If Caddy does not have a matching default certificate, the TLS handshake fails with `ERR_SSL_PROTOCOL_ERROR`. `FLASHER_HOST` in `.env` makes Caddy issue a self-signed certificate for that IP address or hostname and uses `default_sni` for connections without SNI. The default is `localhost`, which is suitable only for local access.

## Login and Accounts

The tool enables **multi-user login**. Users must log in before they can list, upload, or delete firmware, or flash a device.

- On its first run, `server.py` automatically creates the default administrator account **`admin` / `admin`** and prints a console notice. Log in and immediately change the password under Management Console → User Management.
- Two roles are available:
  - **admin**: Manage users, upload/delete firmware, flash devices, and use the serial monitor.
  - **operator**: Select and flash existing images and use the serial monitor. Operators cannot upload or delete firmware and cannot access the Management Console.
- Accounts are stored in `tools/flasher/users.json`. Passwords use salted pbkdf2-sha256 hashes, and the file is **gitignored**. Use `--users PATH` to select another location.
- Sessions use in-memory Bearer tokens that expire after 12 hours. **Users must log in again after restarting `server.py`.**

> Security boundary: WebSerial is available only on `localhost` or over HTTPS. When the tool runs only on the local computer, login may use local plaintext HTTP. **Do not expose this service to an untrusted LAN.**

## Workflow

1. **Management Console** (Management Console in the upper-right corner, or `/admin.html`): Drag and drop or click to upload a `.bin` file. Region build artifacts are grouped by type under `dist/full/`, `dist/firmware/`, `dist/spiffs/`, and similar directories; select type **`full`** when uploading a complete image. Other files are automatically classified by filename as firmware, file system, bootloader, partition table, or OTA data, and the type can also be selected manually.
2. **Flasher** (home page `/`): The tool opens in Full Flash mode by default. Select a complete image, connect the device, and start flashing. A complete image must be exactly **8 MiB**. The flash plan always uses offset `0x0`, capacity `8MB`, and a forced full-chip erase, including NVS and old configuration. The UI does not allow the erase to be disabled or the capacity to be changed.
3. To retain the original per-partition update workflow, switch to Partition Flash mode. After selecting Refresh List, each row shows only images matching that partition type; for example, the bootloader row does not list `firmware.bin`. You can still select offsets, flash capacity, and whether to erase the full chip. After flashing, the device automatically restarts with `hard_reset`. For the ESP32-S3 native USB Serial/JTAG interface, the tool sends an RTS hard-reset pulse equivalent to PlatformIO before configuring GatewayID.
4. **Optional: Write GatewayID after flashing**: Both flashing modes retain the original GatewayID workflow. Select Write GatewayID After Flashing, then enter a 16-digit hexadecimal EUI and the device's web login password (factory default: `wifi!0804`). After flashing and reset, the tool automatically sends `auth` and `set gw` at **115200**, matching the firmware's `debug_cli` protocol. On H1/UART0 (GD6-Downloader), the tool deasserts DTR and pulses RTS after opening the port so the USB-UART auto-reset circuit does not leave the chip in download mode. Native ESP32-S3 USB-Serial-JTAG (VID `0x303A`) skips that pulse to avoid CDC re-enumeration. The device firmware must include the debug serial CLI; flashing the file-system partition containing `global_conf.json` at the same time is recommended.
5. After flashing, switch to the Serial Monitor tab to view device output and press Enter to send a command.

## Partition Flash Table

The flash table contains five rows. Default offsets match this repository's `partitions.csv` for the 8 MB dual-OTA layout:

| Partition | Offset | Description |
|---|---|---|
| bootloader | `0x0` | ESP32-S3; automatically adjusted after connection according to the chip model (`0x1000` for ESP32/S2) |
| partition-table | `0x8000` | |
| otadata | `0xf000` | |
| firmware / App | `0x20000` | Corresponds to `ota_0` |
| file-system image / fs | `0x5A0000` | Corresponds to `storage` (SPIFFS) |

- **Routine firmware update**: Select an image only for firmware / App. The first three rows—bootloader, partition table, and OTA data—are disabled by default and do not need to be reflashed.
- **Initial flash of a blank or fully erased chip**: Upload the matching `bootloader.bin`, `partition-table.bin`, and `ota_data_initial.bin` files to the Management Console. PlatformIO build artifacts are under `.pio/build/<env>/`, with the partition table in its `partition_table/` subdirectory. Select an image in each of the first three rows; selecting an image automatically enables that row. Then flash them together with App and fs.
- Every row's offset can be edited manually. After changing the layout in `partitions.csv`, update the default offsets in `ROWS` in `app.js`.

## If the Device Cannot Connect

Hold the board's **BOOT** button, press **EN/RST** once, then retry after the board enters download mode.
