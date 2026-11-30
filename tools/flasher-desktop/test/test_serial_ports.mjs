import assert from 'node:assert/strict';
import test from 'node:test';
import {
  compareComPorts,
  decodeWindowsOutput,
  extractVidPid,
  formatPortLabel,
  matchElectronSerialPort,
  mergeSerialPorts,
  normalizeComName,
  parsePnputilText,
  parsePnputilXml,
  parseSerialCommRegistry,
} from '../src/serial-ports.mjs';

test('normalizeComName strips Win32 prefix and normalizes casing', () => {
  assert.equal(normalizeComName('com51'), 'COM51');
  assert.equal(normalizeComName('\\\\.\\COM12'), 'COM12');
  assert.equal(normalizeComName('  COM3  '), 'COM3');
  assert.equal(normalizeComName('LPT1'), '');
  assert.equal(normalizeComName(''), '');
});

test('decodeWindowsOutput decodes valid UTF-8 and falls back to GB18030 for CP936 bytes', () => {
  const utf8Buf = Buffer.from('USB 串行设备 (COM51)', 'utf8');
  assert.equal(decodeWindowsOutput(utf8Buf, 936), 'USB 串行设备 (COM51)');

  // Exact GBK/GB18030 bytes for "USB 串行设备 (COM51)"
  const gbkBuf = Buffer.from([
    0x55, 0x53, 0x42, 0x20,
    0xb4, 0xae, 0xd0, 0xd0, 0xc9, 0xe8, 0xb1, 0xb8,
    0x20, 0x28, 0x43, 0x4f, 0x4d, 0x35, 0x31, 0x29,
  ]);
  assert.equal(decodeWindowsOutput(gbkBuf, 936), 'USB 串行设备 (COM51)');
});

test('parsePnputilXml parses connected COM ports, skips LPT and stopped devices, and extracts VID/PID', () => {
  const xml = `<?xml version="1.0" encoding="utf-8"?>
<PnpUtil Version="10.0.26200">
  <Device InstanceId="USB\\VID_303A&amp;PID_1001&amp;MI_00\\6&amp;23a502ee&amp;0&amp;0000">
    <DeviceDescription>USB 串行设备 (COM51)</DeviceDescription>
    <ClassName>Ports</ClassName>
    <ManufacturerName>Microsoft</ManufacturerName>
    <Status>Started</Status>
    <DriverName>usbser.inf</DriverName>
  </Device>
  <Device InstanceId="USB\\VID_1A86&amp;PID_7523\\5&amp;1234&amp;0&amp;2">
    <DeviceDescription>USB-SERIAL CH340 (COM4)</DeviceDescription>
    <ClassName>Ports</ClassName>
    <ManufacturerName>wch.cn</ManufacturerName>
    <Status>Started</Status>
    <DriverName>ch341ser.inf</DriverName>
  </Device>
  <Device InstanceId="ACPI\\PNP0400\\4&amp;1234">
    <DeviceDescription>Printer Port (LPT1)</DeviceDescription>
    <Status>Started</Status>
  </Device>
  <Device InstanceId="USB\\VID_10C4&amp;PID_EA60\\0001">
    <DeviceDescription>Silicon Labs CP210x (COM9)</DeviceDescription>
    <Status>Disconnected</Status>
  </Device>
</PnpUtil>`;

  const ports = parsePnputilXml(xml);
  assert.equal(ports.length, 2);

  assert.equal(ports[0].portName, 'COM51');
  assert.equal(ports[0].cleanName, 'USB 串行设备');
  assert.equal(ports[0].vendorId, '303A');
  assert.equal(ports[0].productId, '1001');
  assert.equal(ports[0].usbVendorId, 0x303a);
  assert.equal(ports[0].usbProductId, 0x1001);
  assert.equal(ports[0].chipHint, 'ESP32-S3 USB-JTAG');
  assert.equal(ports[0].label, 'COM51 — USB 串行设备 [ESP32-S3 USB-JTAG · 303A:1001]');

  assert.equal(ports[1].portName, 'COM4');
  assert.equal(ports[1].chipHint, 'CH340');
  assert.equal(ports[1].label, 'COM4 — USB-SERIAL CH340 [CH340 · 1A86:7523]');
});

test('parsePnputilText parses both English and Chinese plain-text fallback output', () => {
  const txt = `Microsoft PnP Utility

Instance ID:                USB\\VID_303A&PID_1001&MI_00\\6&23a502ee&0&0000
Device Description:         USB Serial Device (COM12)
Manufacturer Name:          Microsoft
Status:                     Started

实例 ID:                    USB\\VID_10C4&PID_EA60\\0001
设备描述:                   Silicon Labs CP210x USB to UART Bridge (COM3)
制造商名称:                 Silicon Laboratories
状态:                       已启动
`;
  const ports = parsePnputilText(txt);
  assert.equal(ports.length, 2);
  assert.equal(ports[0].portName, 'COM12');
  assert.equal(ports[1].portName, 'COM3');
  assert.equal(ports[1].chipHint, 'CP210x');
});

test('parseSerialCommRegistry extracts active COM names and mergeSerialPorts sorts numerically', () => {
  const regOut = `
HKEY_LOCAL_MACHINE\\HARDWARE\\DEVICEMAP\\SERIALCOMM
    \\Device\\USBSER000    REG_SZ    COM51
    \\Device\\VCP0         REG_SZ    COM3
    \\Device\\BthModem0    REG_SZ    COM12
`;
  const regNames = parseSerialCommRegistry(regOut);
  assert.deepEqual(regNames, ['COM3', 'COM12', 'COM51']);

  const pnp = parsePnputilXml(`
<PnpUtil>
  <Device InstanceId="USB\\VID_303A&amp;PID_1001\\1">
    <DeviceDescription>USB 串行设备 (COM51)</DeviceDescription>
    <Status>Started</Status>
  </Device>
</PnpUtil>`);

  const merged = mergeSerialPorts(pnp, regNames);
  assert.deepEqual(merged.map((p) => p.portName), ['COM3', 'COM12', 'COM51']);
  assert.equal(merged[0].source, 'registry');
  assert.equal(merged[2].source, 'pnputil-xml');
  assert.equal(merged[2].usbVendorId, 0x303a);
});

test('compareComPorts sorts numerically instead of lexicographically', () => {
  const sorted = ['COM51', 'COM12', 'COM3', 'COM4'].sort(compareComPorts);
  assert.deepEqual(sorted, ['COM3', 'COM4', 'COM12', 'COM51']);
});

test('extractVidPid and formatPortLabel handle ports without USB IDs', () => {
  assert.deepEqual(extractVidPid('ACPI\\PNP0501\\1'), {
    vendorId: null,
    productId: null,
    usbVendorId: null,
    usbProductId: null,
  });
  assert.equal(
    formatPortLabel({ portName: 'COM1', displayName: 'Communications Port (COM1)' }),
    'COM1 — Communications Port',
  );
});

test('matchElectronSerialPort requires an exact COM match and never falls back to another port', () => {
  const portList = [
    { portId: 'id-3', portName: 'COM3', displayName: 'CH340' },
    { portId: 'id-51', portName: 'COM51', displayName: 'ESP32-S3' },
  ];
  assert.equal(matchElectronSerialPort(portList, 'com51')?.portId, 'id-51');
  assert.equal(matchElectronSerialPort(portList, '\\\\.\\COM3')?.portId, 'id-3');
  assert.equal(matchElectronSerialPort(portList, 'COM99'), null);
  assert.equal(matchElectronSerialPort(portList, ''), null);
  assert.equal(matchElectronSerialPort([], 'COM3'), null);
});
