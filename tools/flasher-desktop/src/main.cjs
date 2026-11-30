'use strict';

const fs = require('node:fs');
const fsp = require('node:fs/promises');
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const {
  app,
  BrowserWindow,
  dialog,
  ipcMain,
  Menu,
  protocol,
  screen,
  session,
} = require('electron');

const APP_SCHEME = 'flasher';
const APP_HOST = 'app';
const APP_ORIGIN = `${APP_SCHEME}://${APP_HOST}`;
const WM_DEVICECHANGE = 0x0219;

const STATIC_MIME_TYPES = Object.freeze({
  '.html': 'text/html; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.mjs': 'application/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.ico': 'image/x-icon',
  '.map': 'application/json',
});

const SMOKE_TEST = process.argv.includes('--smoke-test');
const OPEN_DEVTOOLS = process.argv.includes('--devtools');

function parseArgValue(flag) {
  const idx = process.argv.indexOf(flag);
  if (idx >= 0 && idx + 1 < process.argv.length) {
    return process.argv[idx + 1];
  }
  return '';
}

const SMOKE_DIR_ARG = parseArgValue('--smoke-dir');

protocol.registerSchemesAsPrivileged([
  {
    scheme: APP_SCHEME,
    privileges: {
      standard: true,
      secure: true,
      supportFetchAPI: true,
      corsEnabled: true,
      stream: true,
    },
  },
]);

function resolveFlasherDir() {
  if (app.isPackaged) {
    return path.join(process.resourcesPath, 'flasher');
  }
  return path.resolve(__dirname, '..', '..', 'flasher');
}

function resolveIconPath() {
  const icoPath = path.resolve(__dirname, '..', 'assets', 'icon.ico');
  const pngPath = path.resolve(__dirname, '..', 'assets', 'icon.png');
  if (process.platform === 'win32' && fs.existsSync(icoPath)) return icoPath;
  if (fs.existsSync(pngPath)) return pngPath;
  return undefined;
}

function stripExternalFontLinks(htmlText) {
  return htmlText.replace(
    /<link\b[^>]*href=["']https?:\/\/fonts\.(?:googleapis|gstatic)\.com[^"']*["'][^>]*>\s*/gi,
    '',
  );
}

function isPathWithinDir(candidate, rootDir) {
  const rel = path.relative(
    process.platform === 'win32' ? rootDir.toLowerCase() : rootDir,
    process.platform === 'win32' ? candidate.toLowerCase() : candidate,
  );
  return rel !== '' && !rel.startsWith('..') && !path.isAbsolute(rel);
}

function clampWindowBounds(savedBounds) {
  const defaults = { width: 1220, height: 860 };
  if (!savedBounds) return defaults;
  const width = Math.max(880, savedBounds.width || defaults.width);
  const height = Math.max(640, savedBounds.height || defaults.height);
  if (typeof savedBounds.x !== 'number' || typeof savedBounds.y !== 'number') {
    return { width, height };
  }
  const displays = screen.getAllDisplays();
  const visible = displays.some(({ workArea }) => (
    savedBounds.x < workArea.x + workArea.width - 80
    && savedBounds.x + width > workArea.x + 80
    && savedBounds.y < workArea.y + workArea.height - 60
    && savedBounds.y + height > workArea.y + 40
  ));
  if (!visible) return { width, height };
  return { x: savedBounds.x, y: savedBounds.y, width, height };
}

let mainWindow = null;
let pendingPortName = null;
let lastPortsSignature = '';
let portRefreshTimer = null;

async function bootstrap() {
  const flasherDir = resolveFlasherDir();
  const [serialMod, firmwareMod, settingsMod] = await Promise.all([
    import(pathToFileURL(path.join(__dirname, 'serial-ports.mjs')).href),
    import(pathToFileURL(path.join(__dirname, 'local-firmware.mjs')).href),
    import(pathToFileURL(path.join(__dirname, 'settings-store.mjs')).href),
  ]);

  let sharedImageTypes = null;
  try {
    sharedImageTypes = await firmwareMod.loadSharedImageTypes(flasherDir);
  } catch {
    sharedImageTypes = null;
  }

  const firmwareGuard = firmwareMod.createFirmwareAccessGuard({
    guessImageType: sharedImageTypes?.guessImageType,
    validTypes: sharedImageTypes?.IMAGE_TYPES,
  });

  const settingsPath = SMOKE_TEST
    ? path.join(app.getPath('temp'), `gd6-flasher-smoke-settings-${process.pid}.json`)
    : path.join(app.getPath('userData'), 'settings.json');
  const settingsStore = settingsMod.createSettingsStore(settingsPath);
  const initialSettings = settingsStore.get();
  if (initialSettings.firmwareDir) {
    try {
      await firmwareGuard.setRootDir(initialSettings.firmwareDir);
    } catch {
      settingsStore.save({ firmwareDir: '' });
    }
  }

  // Register custom offline protocol serving shared tools/flasher assets.
  const realFlasherDir = await fsp.realpath(flasherDir);
  protocol.handle(APP_SCHEME, async (request) => {
    try {
      const url = new URL(request.url);
      if (url.hostname !== APP_HOST) {
        return new Response('Forbidden', { status: 403 });
      }
      let relPath = decodeURIComponent(url.pathname).replace(/^\/+/, '');
      if (!relPath) relPath = 'index.html';
      const candidate = path.resolve(realFlasherDir, relPath);
      if (candidate !== realFlasherDir && !isPathWithinDir(candidate, realFlasherDir)) {
        return new Response('Forbidden', { status: 403 });
      }
      const ext = path.extname(candidate).toLowerCase();
      const contentType = STATIC_MIME_TYPES[ext];
      if (!contentType) {
        return new Response('Forbidden', { status: 403 });
      }
      let realFile;
      try {
        realFile = await fsp.realpath(candidate);
      } catch {
        return new Response('Not Found', { status: 404 });
      }
      if (!isPathWithinDir(realFile, realFlasherDir)) {
        return new Response('Forbidden', { status: 403 });
      }
      const raw = await fsp.readFile(realFile);
      const isIndexHtml = relPath === 'index.html';
      const body = isIndexHtml
        ? Buffer.from(stripExternalFontLinks(raw.toString('utf8')), 'utf8')
        : raw;
      const headers = {
        'Content-Type': contentType,
        'Cache-Control': 'no-store',
      };
      if (isIndexHtml) {
        headers['Content-Security-Policy'] = [
          "default-src 'self' flasher:",
          "script-src 'self' flasher:",
          "style-src 'self' 'unsafe-inline' flasher:",
          "img-src 'self' data: blob: flasher:",
          "connect-src 'self' flasher:",
          "font-src 'self' data: flasher:",
          "object-src 'none'",
          "base-uri 'self'",
        ].join('; ');
      }
      return new Response(body, {
        status: 200,
        headers,
      });
    } catch {
      return new Response('Internal Error', { status: 500 });
    }
  });

  // Enforce strict offline mode: cancel any unintended external network requests.
  session.defaultSession.webRequest.onBeforeRequest((details, callback) => {
    const url = details.url || '';
    const allowed = (
      url.startsWith(`${APP_ORIGIN}/`)
      || url.startsWith('devtools://')
      || url.startsWith('chrome-extension://')
      || url.startsWith('data:')
      || url.startsWith('blob:')
    );
    callback({ cancel: !allowed });
  });

  // WebSerial permissions & deterministic COM port selection.
  session.defaultSession.setPermissionCheckHandler((_webContents, permission) => (
    permission === 'serial' || permission === 'clipboard-sanitized-write'
  ));

  session.defaultSession.setDevicePermissionHandler((details) => (
    details.deviceType === 'serial'
  ));

  session.defaultSession.on('select-serial-port', (event, portList, _webContents, callback) => {
    event.preventDefault();
    const target = pendingPortName;
    pendingPortName = null;
    const matched = serialMod.matchElectronSerialPort(portList, target);
    if (matched) {
      callback(matched.portId);
    } else {
      callback('');
    }
  });

  // IPC handlers
  ipcMain.handle('app:info', () => ({
    version: app.getVersion(),
    isPackaged: app.isPackaged,
    platform: process.platform,
    arch: process.arch,
  }));

  ipcMain.handle('settings:get', () => {
    const current = settingsStore.get();
    if (current.firmwareDir && !fs.existsSync(current.firmwareDir)) {
      return settingsStore.save({ firmwareDir: '' });
    }
    return current;
  });

  ipcMain.handle('settings:save-last-port', (_event, portName) => {
    const norm = serialMod.normalizeComName(portName);
    if (!norm) return settingsStore.get();
    return settingsStore.save({ lastPortName: norm });
  });

  ipcMain.handle('serial:list-ports', async () => {
    const ports = await serialMod.listWindowsSerialPorts();
    lastPortsSignature = JSON.stringify(ports.map((p) => `${p.portName}|${p.displayName}|${p.instanceId}`));
    return ports;
  });

  ipcMain.handle('serial:select-pending-port', (_event, portName) => {
    const norm = serialMod.normalizeComName(portName);
    if (!norm) throw new Error('Invalid COM port name');
    pendingPortName = norm;
    settingsStore.save({ lastPortName: norm });
    return norm;
  });

  ipcMain.handle('serial:clear-pending-port', () => {
    pendingPortName = null;
  });

  ipcMain.handle('firmware:pick-dir', async () => {
    const current = settingsStore.get();
    const defaultPath = current.firmwareDir && fs.existsSync(current.firmwareDir)
      ? current.firmwareDir
      : undefined;
    const result = await dialog.showOpenDialog(mainWindow, {
      title: '选择本地固件目录 / Select Firmware Folder',
      defaultPath,
      properties: ['openDirectory'],
    });
    if (result.canceled || !result.filePaths.length) {
      return null;
    }
    const chosenDir = result.filePaths[0];
    const scan = await firmwareGuard.scanRoot(chosenDir);
    settingsStore.save({ firmwareDir: scan.dir });
    return scan;
  });

  ipcMain.handle('firmware:scan-dir', async (_event, dirPath) => {
    const target = dirPath || firmwareGuard.getRootDir() || settingsStore.get().firmwareDir;
    if (!target) {
      return { dir: '', files: [], counts: {} };
    }
    const scan = await firmwareGuard.scanRoot(target);
    settingsStore.save({ firmwareDir: scan.dir });
    return scan;
  });

  ipcMain.handle('firmware:pick-file', async (_event, options = {}) => {
    const current = settingsStore.get();
    const defaultPath = current.firmwareDir && fs.existsSync(current.firmwareDir)
      ? current.firmwareDir
      : undefined;
    const result = await dialog.showOpenDialog(mainWindow, {
      title: options.title || '选择本地镜像文件 / Select Firmware Image',
      defaultPath,
      filters: [
        { name: 'Firmware Images (*.bin, *.img, *.app)', extensions: ['bin', 'img', 'app'] },
        { name: 'All Files', extensions: ['*'] },
      ],
      properties: ['openFile'],
    });
    if (result.canceled || !result.filePaths.length) {
      return null;
    }
    return firmwareGuard.allowExplicitFile(result.filePaths[0], {
      forcedType: options.forcedType || '',
    });
  });

  ipcMain.handle('firmware:register-dropped-file', async (_event, filePath, options = {}) => {
    return firmwareGuard.allowExplicitFile(filePath, {
      forcedType: options.forcedType || '',
    });
  });

  ipcMain.handle('firmware:read-file', async (_event, filePath) => {
    return firmwareGuard.readAllowedFile(filePath);
  });

  ipcMain.handle('firmware:check-exist', (_event, filePaths) => {
    if (!Array.isArray(filePaths)) return {};
    const out = {};
    for (const p of filePaths) {
      if (typeof p === 'string') {
        out[p] = firmwareGuard.hasExistingFile(p);
      }
    }
    return out;
  });

  async function refreshAndNotifyPorts() {
    if (!mainWindow || mainWindow.isDestroyed()) return;
    try {
      const ports = await serialMod.listWindowsSerialPorts();
      const sig = JSON.stringify(ports.map((p) => `${p.portName}|${p.displayName}|${p.instanceId}`));
      if (sig !== lastPortsSignature) {
        lastPortsSignature = sig;
        mainWindow.webContents.send('serial:ports-changed', ports);
      }
    } catch {
      // Best-effort hot-plug refresh; user can always click Refresh manually.
    }
  }

  function schedulePortRefresh() {
    if (portRefreshTimer) clearTimeout(portRefreshTimer);
    portRefreshTimer = setTimeout(() => {
      portRefreshTimer = null;
      refreshAndNotifyPorts();
    }, 250);
  }

  function createMainWindow() {
    const bounds = clampWindowBounds(settingsStore.get().windowBounds);
    mainWindow = new BrowserWindow({
      ...bounds,
      minWidth: 880,
      minHeight: 640,
      title: `GD6 Flasher v${app.getVersion()}`,
      icon: resolveIconPath(),
      backgroundColor: '#f4f5f4',
      show: !SMOKE_TEST,
      webPreferences: {
        preload: path.join(__dirname, 'preload.cjs'),
        contextIsolation: true,
        nodeIntegration: false,
        sandbox: true,
        spellcheck: false,
      },
    });

    if (app.isPackaged && !OPEN_DEVTOOLS) {
      Menu.setApplicationMenu(null);
    }

    mainWindow.webContents.setWindowOpenHandler(() => ({ action: 'deny' }));
    mainWindow.webContents.on('will-navigate', (event, navUrl) => {
      if (!navUrl.startsWith(`${APP_ORIGIN}/`)) {
        event.preventDefault();
      }
    });

    if (!SMOKE_TEST) {
      let saveTimer = null;
      const persistBounds = () => {
        if (!mainWindow || mainWindow.isDestroyed() || mainWindow.isMinimized() || mainWindow.isMaximized()) {
          return;
        }
        if (saveTimer) clearTimeout(saveTimer);
        saveTimer = setTimeout(() => {
          if (mainWindow && !mainWindow.isDestroyed()) {
            settingsStore.save({ windowBounds: mainWindow.getBounds() });
          }
        }, 400);
      };
      mainWindow.on('resize', persistBounds);
      mainWindow.on('move', persistBounds);
    }

    if (process.platform === 'win32' && typeof mainWindow.hookWindowMessage === 'function') {
      mainWindow.hookWindowMessage(WM_DEVICECHANGE, () => {
        schedulePortRefresh();
      });
    }

    mainWindow.on('closed', () => {
      if (portRefreshTimer) {
        clearTimeout(portRefreshTimer);
        portRefreshTimer = null;
      }
      mainWindow = null;
    });

    if (OPEN_DEVTOOLS) {
      mainWindow.webContents.openDevTools({ mode: 'detach' });
    }

    return mainWindow;
  }

  const win = createMainWindow();

  if (SMOKE_TEST) {
    await runSmokeTest(win, firmwareGuard);
    return;
  }

  await win.loadURL(`${APP_ORIGIN}/index.html`);
}

async function runSmokeTest(win, firmwareGuard) {
  const consoleErrors = [];
  win.webContents.on('console-message', (event) => {
    const level = event?.level;
    const isErrOrWarn = level === 'warning' || level === 'error' || (typeof level === 'number' && level >= 2);
    if (isErrOrWarn) {
      consoleErrors.push({
        level,
        message: event?.message ?? '',
        line: event?.lineNumber,
        sourceId: event?.sourceId,
      });
    }
  });
  win.webContents.on('did-fail-load', (_event, errorCode, errorDescription, validatedURL) => {
    consoleErrors.push({ level: 'error', message: `did-fail-load ${errorCode}: ${errorDescription} (${validatedURL})` });
  });

  try {
    await win.loadURL(`${APP_ORIGIN}/index.html`);
    // Wait briefly for init() to complete initial port scan and esptool-js preload
    await new Promise((resolve) => setTimeout(resolve, 900));

    const smokeDir = SMOKE_DIR_ARG || (!app.isPackaged ? path.resolve(__dirname, '..', '..', '..', 'dist') : '');
    const hasSmokeDir = Boolean(smokeDir && fs.existsSync(smokeDir));

    const report = await win.webContents.executeJavaScript(`(async () => {
      const desktop = window.flasherDesktop;
      const esptoolMod = await import('./vendor/esptool-js.bundle.js');
      const ports = await desktop.listSerialPorts();
      let webSerialGetPortsOk = false;
      let webSerialError = null;
      try {
        const granted = await navigator.serial.getPorts();
        webSerialGetPortsOk = Array.isArray(granted);
      } catch (err) {
        webSerialError = err && err.message ? err.message : String(err);
      }
      let scan = null;
      const smokeDir = ${JSON.stringify(hasSmokeDir ? smokeDir : '')};
      if (smokeDir) {
        scan = await desktop.scanFirmwareDir(smokeDir);
      }
      const navAdmin = document.querySelector('#nav-admin');
      const userbox = document.querySelector('#userbox');
      const banner = document.querySelector('#serial-banner');
      const portSelect = document.querySelector('#port-select');
      const localDirBar = document.querySelector('#local-dir-bar');
      return {
        href: location.href,
        isSecureContext: window.isSecureContext,
        hasWebSerial: 'serial' in navigator,
        webSerialGetPortsOk,
        webSerialError,
        isDesktop: !!desktop?.isDesktop,
        bodyDesktopClass: document.body.classList.contains('desktop'),
        navAdminHidden: !!navAdmin && getComputedStyle(navAdmin).display === 'none',
        userboxHidden: !!userbox && getComputedStyle(userbox).display === 'none',
        serialBannerShown: !!banner && banner.classList.contains('show'),
        portSelectVisible: !!portSelect && getComputedStyle(portSelect).display !== 'none',
        localDirBarVisible: !!localDirBar && getComputedStyle(localDirBar).display !== 'none',
        esptoolLoaded: typeof esptoolMod.ESPLoader === 'function' && typeof esptoolMod.Transport === 'function',
        portsCount: ports.length,
        ports: ports.map(p => ({ portName: p.portName, label: p.label, vendorId: p.vendorId, productId: p.productId })),
        scanSummary: scan ? { dir: scan.dir, total: scan.files.length, counts: scan.counts } : null,
      };
    })()`);

    const checks = {
      loadedFlasherOrigin: report.href.startsWith(`${APP_ORIGIN}/index.html`),
      secureContext: report.isSecureContext === true,
      hasWebSerial: report.hasWebSerial === true,
      webSerialGetPortsOk: report.webSerialGetPortsOk === true,
      isDesktop: report.isDesktop === true,
      bodyDesktopClass: report.bodyDesktopClass === true,
      navAdminHidden: report.navAdminHidden === true,
      userboxHidden: report.userboxHidden === true,
      noWebSerialBanner: report.serialBannerShown === false,
      portSelectVisible: report.portSelectVisible === true,
      localDirBarVisible: report.localDirBarVisible === true,
      esptoolLoaded: report.esptoolLoaded === true,
      noConsoleErrors: consoleErrors.length === 0,
    };

    const ok = Object.values(checks).every(Boolean);
    process.stdout.write(`${JSON.stringify({ ok, checks, report, consoleErrors }, null, 2)}\n`);
    app.exit(ok ? 0 : 1);
  } catch (err) {
    process.stderr.write(`Smoke test failed: ${err && err.stack ? err.stack : String(err)}\n`);
    app.exit(1);
  }
}

if (!SMOKE_TEST) {
  const gotLock = app.requestSingleInstanceLock();
  if (!gotLock) {
    app.quit();
  } else {
    app.on('second-instance', () => {
      if (!mainWindow) return;
      if (mainWindow.isMinimized()) mainWindow.restore();
      mainWindow.focus();
    });
  }
}

app.whenReady().then(bootstrap).catch((err) => {
  process.stderr.write(`Fatal startup error: ${err && err.stack ? err.stack : String(err)}\n`);
  app.exit(1);
});

app.on('window-all-closed', () => {
  app.quit();
});
