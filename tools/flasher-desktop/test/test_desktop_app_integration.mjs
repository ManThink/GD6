import assert from 'node:assert/strict';
import fsp from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';
import { createSettingsStore, sanitizeSettings } from '../src/settings-store.mjs';

const FLASHER_DIR = path.resolve(import.meta.dirname, '..', '..', 'flasher');
const DESKTOP_DIR = path.resolve(import.meta.dirname, '..');

test('shared index.html exposes desktop-only hooks without breaking web defaults', async () => {
  const html = await fsp.readFile(path.join(FLASHER_DIR, 'index.html'), 'utf8');
  assert.match(html, /\.desktop-only,\.desktop-only-inline,\.desktop-only-block\{display:none !important\}/);
  assert.match(html, /id="port-select"/);
  assert.match(html, /id="btn-refresh-ports"/);
  assert.match(html, /id="local-dir-bar"/);
  assert.match(html, /id="btn-pick-dir"/);
  assert.match(html, /id="btn-pick-full"/);
  assert.match(html, /<input type="checkbox" id="opt-watchdog-feed" checked>/);
});

test('shared app.js wires desktop offline bridge cleanly while preserving web fallback', async () => {
  const app = await fsp.readFile(path.join(FLASHER_DIR, 'app.js'), 'utf8');
  assert.match(app, /window\.flasherDesktop\?\.isDesktop/);
  assert.match(app, /if\(isDesktop\)\{\s*document\.body\.classList\.add\('desktop'\)/);
  assert.match(app, /desktop\.selectPendingPort\(targetCom\)/);
  assert.match(app, /desktop\.clearPendingPort\(\)/);
  assert.match(app, /desktop\.scanFirmwareDir\(desktopFirmwareDir\)/);
  assert.match(app, /desktop\.readFirmwareFile\(rec\.filePath\)/);
  assert.match(app, /desktop\.onPortsChanged\(/);
  // Busy guard protects ESP32-S3 USB-Serial-JTAG reset re-enumeration from auto-disconnect
  assert.match(app, /if\(!busy && portRef && selectedDesktopPort && !ports\.some/);
});

test('main.cjs enforces offline protocol, exact COM matching, and secure BrowserWindow flags', async () => {
  const mainSrc = await fsp.readFile(path.join(DESKTOP_DIR, 'src', 'main.cjs'), 'utf8');
  const preloadSrc = await fsp.readFile(path.join(DESKTOP_DIR, 'src', 'preload.cjs'), 'utf8');

  assert.match(mainSrc, /protocol\.registerSchemesAsPrivileged/);
  assert.match(mainSrc, /select-serial-port/);
  assert.match(mainSrc, /matchElectronSerialPort\(portList, target\)/);
  assert.match(mainSrc, /hookWindowMessage\(WM_DEVICECHANGE/);
  assert.match(mainSrc, /contextIsolation:\s*true/);
  assert.match(mainSrc, /nodeIntegration:\s*false/);
  assert.match(mainSrc, /sandbox:\s*true/);
  assert.match(mainSrc, /stripExternalFontLinks/);
  assert.match(preloadSrc, /contextBridge\.exposeInMainWorld\('flasherDesktop'/);
  assert.match(preloadSrc, /webUtils\.getPathForFile\(file\)/);
});

test('settings-store persists sanitized preferences atomically and recovers from corrupt JSON', async () => {
  const tmpDir = await fsp.mkdtemp(path.join(os.tmpdir(), 'gd6-settings-test-'));
  try {
    const file = path.join(tmpDir, 'settings.json');
    const store = createSettingsStore(file);
    assert.deepEqual(store.get(), { firmwareDir: '', lastPortName: '', windowBounds: null });

    store.save({
      firmwareDir: 'C:\\firmware\\dist',
      lastPortName: 'com51',
      windowBounds: { x: 100, y: 120, width: 1280, height: 840 },
    });

    const reloaded = createSettingsStore(file);
    assert.deepEqual(reloaded.get(), {
      firmwareDir: 'C:\\firmware\\dist',
      lastPortName: 'COM51',
      windowBounds: { x: 100, y: 120, width: 1280, height: 840 },
    });

    // Reject implausible window bounds
    assert.equal(sanitizeSettings({ windowBounds: { width: 10, height: 10 } }).windowBounds, null);

    // Recover cleanly from corrupt JSON
    await fsp.writeFile(file, '{not valid json', 'utf8');
    const recovered = createSettingsStore(file);
    assert.deepEqual(recovered.get(), { firmwareDir: '', lastPortName: '', windowBounds: null });
  } finally {
    await fsp.rm(tmpDir, { recursive: true, force: true });
  }
});
