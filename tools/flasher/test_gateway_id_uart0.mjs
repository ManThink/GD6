import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';

const app = await readFile(new URL('./app.js', import.meta.url), 'utf8');

const GW_SECTION_START = '// ---------- post-flash GatewayID via debug CLI ----------';
const GW_SECTION_END = 'function onFlashProgress(';

function sourceSection(startMarker, endMarker) {
  const start = app.indexOf(startMarker);
  const end = app.indexOf(endMarker, start);
  assert.notEqual(start, -1, `源码必须包含 ${startMarker}`);
  assert.notEqual(end, -1, `源码必须包含 ${endMarker}`);
  assert.ok(start < end, `${startMarker} 必须位于 ${endMarker} 之前`);
  return app.slice(start, end);
}

/**
 * USB-UART 自动复位电路（CH340/CP2102 + EN/IO0 晶体管，GD6-Downloader/H1 UART0）：
 * - RTS=true  → EN 拉低（复位）
 * - DTR=true  → IO0 拉低（下载模式采样）
 * 宿主打开串口时通常会置位 DTR，并可能对 RTS 产生毛刺；若复位释放时 DTR 仍为 true，
 * 芯片进入 ROM 下载模式，debug CLI 不会出现。
 *
 * ESP32-S3 原生 USB-Serial-JTAG 没有这套晶体管电路：打开 CDC 口不会把芯片打进下载模式。
 */
function createEspSerialPort(kind, { noisy = false } = {}) {
  const encoder = new TextEncoder();
  const decoder = new TextDecoder();
  let dtr = false;
  let rts = false;
  let opened = false;
  let readerController = null;
  let rxFromHost = '';
  let authed = false;
  let heldInReset = false;
  let downloadMode = false;
  const events = [];

  function inDownloadMode() {
    return downloadMode || heldInReset;
  }

  function applyAutoReset(reason) {
    if (kind === 'usb-serial-jtag') {
      downloadMode = rts === true;
      events.push(['usbjtag-state', { dtr, rts, downloadMode, reason }]);
      return;
    }
    /* 仅在 RTS 下降沿（EN 释放）采样 DTR/IO0；运行中改 DTR 不会进下载模式。 */
    if (rts) {
      heldInReset = true;
      events.push(['uart0-held-reset', { dtr, rts, reason }]);
      return;
    }
    if (heldInReset) {
      heldInReset = false;
      downloadMode = dtr === true;
      events.push(['uart0-reset-release', { dtr, rts, downloadMode, reason }]);
    }
  }

  function emit(text) {
    if (!readerController || !opened || inDownloadMode()) return;
    readerController.enqueue(encoder.encode(text));
  }

  function bootCliIfRunning() {
    if (!opened || inDownloadMode()) return;
    if (noisy) {
      emit('I (1893) debug_cli: USJ driver installed for CLI\r\n');
      emit('I (1893) debug_cli: UART0 driver installed for CLI\r\n');
      emit('I (1903) debug_cli: debug CLI ready (type help) usj=1 uart=1\r\n');
      return;
    }
    emit('I (120) debug_cli: debug CLI ready (type help) usj=1 uart=1\r\n');
  }

  function handleCliLine(line) {
    const cmd = line.trim();
    if (!cmd || inDownloadMode()) return;
    if (cmd === 'get gw') {
      emit('OK gw=5a53012a00000288\r\n');
      return;
    }
    if (cmd.startsWith('auth ')) {
      const pass = cmd.slice(5);
      if (pass === 'wifi!0804') {
        authed = true;
        emit(noisy
          ? 'OK authI (2193) phy_init: phy_version 711,97bcf0a2,Aug 25 2025,19:04:10\r\n'
          : 'OK auth\r\n');
      } else {
        emit('ERR bad password\r\n');
      }
      return;
    }
    if (cmd.startsWith('set gw ')) {
      if (!authed) {
        emit('ERR auth required\r\n');
        return;
      }
      const id = cmd.slice(7).trim();
      emit(noisy
        ? `OK set gw=${id}; rebootingI (2273) wifi_ap: AP started\r\n`
        : `OK set gw=${id}; rebooting\r\n`);
    }
  }

  const port = {
    kind,
    events,
    get readable() {
      return this._readable;
    },
    get writable() {
      return this._writable;
    },
    _readable: null,
    _writable: null,
    getInfo() {
      return kind === 'usb-serial-jtag'
        ? { usbVendorId: 0x303a, usbProductId: 0x1001 }
        : { usbVendorId: 0x1a86, usbProductId: 0x7523 };
    },
    async open() {
      opened = true;
      /* Chrome / Win32 / ttyUSB：打开串口时 DTR 置位。UART0 适配器上这会在复位毛刺后把 IO0 拉低。 */
      dtr = true;
      rts = false;
      if (kind === 'uart0') {
        rts = true;
        applyAutoReset('open-assert-rts');
        rts = false;
        applyAutoReset('open-release-rts');
      } else {
        applyAutoReset('open');
      }
      this._readable = new ReadableStream({
        start(controller) {
          readerController = controller;
        },
      });
      this._writable = new WritableStream({
        write(chunk) {
          if (inDownloadMode()) return;
          rxFromHost += decoder.decode(chunk, { stream: true });
          let idx;
          while ((idx = rxFromHost.indexOf('\n')) >= 0) {
            const line = rxFromHost.slice(0, idx).replace(/\r/g, '');
            rxFromHost = rxFromHost.slice(idx + 1);
            handleCliLine(line);
          }
        },
      });
      bootCliIfRunning();
    },
    async close() {
      opened = false;
      try { readerController?.close(); } catch {}
      readerController = null;
      this._readable = null;
      this._writable = null;
    },
    async setSignals(signals = {}) {
      events.push(['setSignals', { ...signals }]);
      if (Object.prototype.hasOwnProperty.call(signals, 'dataTerminalReady')) {
        dtr = !!signals.dataTerminalReady;
      }
      if (Object.prototype.hasOwnProperty.call(signals, 'requestToSend')) {
        rts = !!signals.requestToSend;
      }
      applyAutoReset('setSignals');
      bootCliIfRunning();
    },
  };
  return port;
}

function loadWriteGatewayId({ portRef, sleepMs = 0 }) {
  const logs = [];
  let source = sourceSection(GW_SECTION_START, GW_SECTION_END);
  source = source.replace('const GW_BOOT_WAIT_MS = 45000;', 'const GW_BOOT_WAIT_MS = 400;');
  source = source.replace('const GW_CMD_TIMEOUT_MS = 8000;', 'const GW_CMD_TIMEOUT_MS = 400;');
  source = source.replace('await sleep(1500);', `await sleep(${sleepMs});`);

  const factory = new Function('runtime', `
    const $=selector=>runtime.element(selector);
    const t=key=>key;
    const logLine=(message, level)=>runtime.logs.push({message, level});
    let abortFlag=false;
    let activeTransport=null;
    let monitoring=false;
    let portRef=runtime.portRef;
    const stopMonitor=async()=>{};
    ${source}
    return { writeGatewayIdAfterFlash, logs: runtime.logs };
  `);

  const elements = new Map([
    ['#gw-id', { value: 'aabbccddeeff0011' }],
    ['#gw-pass', { value: 'wifi!0804' }],
    ['#opt-write-gw', { checked: true }],
    ['#gw-fields', { classList: { toggle() {} } }],
  ]);

  return factory({
    logs,
    portRef,
    element(selector) {
      return elements.get(selector) ?? { value: '', checked: false, classList: { toggle() {} } };
    },
  });
}

test('USB-Serial-JTAG 烧录后可以写入 GatewayID', async () => {
  const port = createEspSerialPort('usb-serial-jtag');
  const { writeGatewayIdAfterFlash, logs } = loadWriteGatewayId({ portRef: port });
  await writeGatewayIdAfterFlash();
  assert.equal(
    logs.some(entry => entry.message === 'msg_gw_ok'),
    true,
    `USB-Serial 应成功写入 GatewayID，实际日志: ${JSON.stringify(logs)}`,
  );
  assert.equal(logs.some(entry => String(entry.message).startsWith('msg_gw_fail')), false);
  assert.equal(
    port.events.some(event => event[0] === 'setSignals'),
    false,
    'USB-Serial-JTAG 不得再拉 DTR/RTS，否则 CDC 会重新枚举',
  );
});

test('UART0（GD6-Downloader/H1）烧录后可以写入 GatewayID', async () => {
  const port = createEspSerialPort('uart0');
  const { writeGatewayIdAfterFlash, logs } = loadWriteGatewayId({ portRef: port });
  await writeGatewayIdAfterFlash();
  assert.equal(
    logs.some(entry => entry.message === 'msg_gw_ok'),
    true,
    `UART0 应成功写入 GatewayID，实际日志: ${JSON.stringify(logs)}`,
  );
  assert.equal(
    logs.some(entry => String(entry.message).startsWith('msg_gw_fail')),
    false,
    `UART0 不应失败，实际日志: ${JSON.stringify(logs)}`,
  );
  const signalCalls = port.events.filter(event => event[0] === 'setSignals').map(event => event[1]);
  assert.deepEqual(signalCalls, [
    { dataTerminalReady: false, requestToSend: true },
    { dataTerminalReady: false, requestToSend: false },
  ]);
});

test('UART0 在 debug_cli 早期日志和 OK auth 粘连 ESP_LOG 时仍能写入', async () => {
  const port = createEspSerialPort('uart0', { noisy: true });
  const { writeGatewayIdAfterFlash, logs } = loadWriteGatewayId({ portRef: port });
  await writeGatewayIdAfterFlash();
  assert.equal(
    logs.some(entry => entry.message === 'msg_gw_ok'),
    true,
    `粘连日志下 UART0 应成功写入，实际: ${JSON.stringify(logs)}`,
  );
  const usjLog = logs.findIndex(entry => /USJ driver installed/i.test(entry.message));
  const readyLog = logs.findIndex(entry => /debug CLI ready/i.test(entry.message));
  const authCmd = logs.findIndex(entry => entry.message === 'msg_gw_auth');
  assert.notEqual(usjLog, -1);
  assert.notEqual(readyLog, -1);
  assert.notEqual(authCmd, -1);
  assert.ok(usjLog < readyLog, '应先看到 USJ 安装日志');
  assert.ok(readyLog < authCmd, '不得在 debug CLI ready 之前发送 auth');
});

test('CLI 行匹配：ready 不含早期 debug_cli 日志，OK auth 允许粘连', () => {
  const source = sourceSection(GW_SECTION_START, GW_SECTION_END);
  const {
    isCliReadyLine,
    isOkAuthLine,
    isOkSetGwLine,
    isCliErrLine,
    isOkGwLine,
  } = new Function('runtime', `
    const $=selector=>runtime.element(selector);
    const t=key=>key;
    const logLine=()=>{};
    let abortFlag=false;
    let activeTransport=null;
    let monitoring=false;
    let portRef=runtime.portRef;
    const stopMonitor=async()=>{};
    ${source}
    return { isCliReadyLine, isOkAuthLine, isOkSetGwLine, isCliErrLine, isOkGwLine };
  `)({
    portRef: {},
    element() { return { value: '', checked: false, classList: { toggle() {} } }; },
  });

  assert.equal(isCliReadyLine('I (1893) debug_cli: USJ driver installed for CLI'), false);
  assert.equal(isCliReadyLine('I (1893) debug_cli: UART0 driver installed for CLI'), false);
  assert.equal(isCliReadyLine('I (1903) debug_cli: debug CLI ready (type help) usj=1 uart=1'), true);
  assert.equal(isOkAuthLine('OK auth'), true);
  assert.equal(isOkAuthLine('OK authI (2193) phy_init: phy_version 711'), true);
  assert.equal(isOkAuthLine('I (1953) debug_cli: auth ok'), false);
  assert.equal(isCliErrLine('ERR bad password'), true);
  assert.equal(isCliErrLine('OK authI (2193) phy_init: phy_version 711'), false);
  assert.equal(isOkGwLine('OK gw=5a53012a00000288'), true);
  assert.equal(isOkSetGwLine('OK set gw=aabbccddeeff0011; rebootingI (2273) wifi_ap: AP started'), true);
});
