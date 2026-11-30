import { execFile } from 'node:child_process';
import { promisify } from 'node:util';

const execFileAsync = promisify(execFile);

const PORTS_CLASS_GUID = '{4d36e978-e325-11ce-bfc1-08002be10318}';
const SERIALCOMM_REG_KEY = 'HKLM\\HARDWARE\\DEVICEMAP\\SERIALCOMM';
const CODEPAGE_REG_KEY = 'HKLM\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage';

const CODEPAGE_MAP = Object.freeze({
  65001: 'utf-8',
  936: 'gb18030',
  54936: 'gb18030',
  950: 'big5',
  932: 'shift_jis',
  949: 'euc-kr',
  1250: 'windows-1250',
  1251: 'windows-1251',
  1252: 'windows-1252',
  1253: 'windows-1253',
  1254: 'windows-1254',
  1255: 'windows-1255',
  1256: 'windows-1256',
  1257: 'windows-1257',
  1258: 'windows-1258',
});

const INACTIVE_STATUS_RE = /^(?:disconnected|stopped|disabled|problem|已断开|已停止|已禁用)/i;

let cachedCodePagePromise = null;

export function normalizeComName(raw) {
  const s = String(raw || '').trim().replace(/^\\\\\.\\/, '');
  const m = s.match(/^(COM\d+)$/i);
  return m ? m[1].toUpperCase() : '';
}

export function compareComPorts(a, b) {
  const na = Number.parseInt(String(a?.portName ?? a).replace(/^COM/i, ''), 10);
  const nb = Number.parseInt(String(b?.portName ?? b).replace(/^COM/i, ''), 10);
  if (!Number.isNaN(na) && !Number.isNaN(nb) && na !== nb) return na - nb;
  return String(a?.portName ?? a).localeCompare(String(b?.portName ?? b));
}

export function decodeWindowsOutput(buffer, codePage = 936) {
  const bytes = buffer instanceof Uint8Array ? buffer : Buffer.from(buffer || '');
  if (!bytes.length) return '';
  try {
    return new TextDecoder('utf-8', { fatal: true }).decode(bytes);
  } catch {
    const encoding = CODEPAGE_MAP[Number(codePage)] || 'gb18030';
    try {
      return new TextDecoder(encoding).decode(bytes);
    } catch {
      return new TextDecoder('utf-8').decode(bytes);
    }
  }
}

function unescapeXml(str) {
  return String(str || '')
    .replace(/&amp;/g, '&')
    .replace(/&lt;/g, '<')
    .replace(/&gt;/g, '>')
    .replace(/&quot;/g, '"')
    .replace(/&apos;/g, "'");
}

export function extractVidPid(instanceId) {
  const src = String(instanceId || '');
  const vidMatch = src.match(/VID_([0-9A-Fa-f]{4})/);
  const pidMatch = src.match(/PID_([0-9A-Fa-f]{4})/);
  const vendorId = vidMatch ? vidMatch[1].toUpperCase() : null;
  const productId = pidMatch ? pidMatch[1].toUpperCase() : null;
  return {
    vendorId,
    productId,
    usbVendorId: vendorId ? Number.parseInt(vendorId, 16) : null,
    usbProductId: productId ? Number.parseInt(productId, 16) : null,
  };
}

export function getChipHint(vendorId, productId) {
  const v = String(vendorId || '').toUpperCase();
  const p = String(productId || '').toUpperCase();
  if (!v) return '';
  if (v === '303A' && p === '1001') return 'ESP32-S3 USB-JTAG';
  if (v === '303A') return 'Espressif USB';
  if (v === '1A86' && (p === '7523' || p === '5523')) return 'CH340';
  if (v === '1A86' && (p === '55D4' || p === '55D3')) return 'CH9102/CH343';
  if (v === '1A86') return 'WCH USB-UART';
  if (v === '10C4' && (p === 'EA60' || p === 'EA70' || p === 'EA71')) return 'CP210x';
  if (v === '0403' && (p === '6001' || p === '6010' || p === '6014' || p === '6015')) return 'FTDI';
  return '';
}

function cleanDescription(desc, portName) {
  const raw = String(desc || '').trim();
  if (!raw) return 'Serial Port';
  const stripped = raw
    .replace(new RegExp(`\\s*\\(${portName}\\)\\s*$`, 'i'), '')
    .trim();
  return stripped || raw;
}

function buildPortRecord({ portName, displayName, instanceId, manufacturer, driverName, source }) {
  const norm = normalizeComName(portName);
  if (!norm) return null;
  const { vendorId, productId, usbVendorId, usbProductId } = extractVidPid(instanceId);
  const cleanName = cleanDescription(displayName, norm);
  const chipHint = getChipHint(vendorId, productId);
  const rec = {
    portName: norm,
    displayName: String(displayName || '').trim() || norm,
    cleanName,
    instanceId: String(instanceId || '').trim(),
    manufacturer: String(manufacturer || '').trim(),
    driverName: String(driverName || '').trim(),
    vendorId,
    productId,
    usbVendorId,
    usbProductId,
    chipHint,
    source: source || 'pnputil',
  };
  rec.label = formatPortLabel(rec);
  return rec;
}

export function formatPortLabel(port) {
  if (!port || !port.portName) return '';
  const namePart = port.cleanName || cleanDescription(port.displayName, port.portName);
  const tags = [];
  if (port.chipHint) tags.push(port.chipHint);
  if (port.vendorId && port.productId) tags.push(`${port.vendorId}:${port.productId}`);
  const suffix = tags.length ? ` [${tags.join(' · ')}]` : '';
  return `${port.portName} — ${namePart}${suffix}`;
}

export function parsePnputilXml(xmlText) {
  const text = String(xmlText || '');
  const devices = [];
  const deviceRe = /<Device\b[^>]*\bInstanceId="([^"]*)"[^>]*>([\s\S]*?)<\/Device>/gi;
  let match;
  while ((match = deviceRe.exec(text)) !== null) {
    const instanceId = unescapeXml(match[1]);
    const body = match[2];
    const tag = (name) => {
      const m = body.match(new RegExp(`<${name}>([\\s\\S]*?)<\\/${name}>`, 'i'));
      return m ? unescapeXml(m[1]).trim() : '';
    };
    const status = tag('Status');
    if (status && INACTIVE_STATUS_RE.test(status)) continue;
    const desc = tag('DeviceDescription');
    const comMatch = desc.match(/\((COM\d+)\)/i);
    if (!comMatch) continue;
    const rec = buildPortRecord({
      portName: comMatch[1],
      displayName: desc,
      instanceId,
      manufacturer: tag('ManufacturerName'),
      driverName: tag('DriverName'),
      source: 'pnputil-xml',
    });
    if (rec) devices.push(rec);
  }
  return devices;
}

export function parsePnputilText(text) {
  const blocks = String(text || '')
    .replace(/\r\n/g, '\n')
    .split(/\n{2,}/);
  const devices = [];
  for (const block of blocks) {
    let instanceId = '';
    let desc = '';
    let manufacturer = '';
    let status = '';
    let driverName = '';
    for (const rawLine of block.split('\n')) {
      const idx = rawLine.indexOf(':');
      if (idx < 0) continue;
      const key = rawLine.slice(0, idx).trim();
      const val = rawLine.slice(idx + 1).trim();
      if (/^(?:Instance ID|实例\s*ID)$/i.test(key)) instanceId = val;
      else if (/^(?:Device Description|设备描述)$/i.test(key)) desc = val;
      else if (/^(?:Manufacturer Name|制造商名称)$/i.test(key)) manufacturer = val;
      else if (/^(?:Status|状态)$/i.test(key)) status = val;
      else if (/^(?:Driver Name|驱动程序名称)$/i.test(key)) driverName = val;
    }
    if (!desc) continue;
    if (status && INACTIVE_STATUS_RE.test(status)) continue;
    const comMatch = desc.match(/\((COM\d+)\)/i);
    if (!comMatch) continue;
    const rec = buildPortRecord({
      portName: comMatch[1],
      displayName: desc,
      instanceId,
      manufacturer,
      driverName,
      source: 'pnputil-text',
    });
    if (rec) devices.push(rec);
  }
  return devices;
}

export function parseSerialCommRegistry(regOutput) {
  const names = new Set();
  for (const line of String(regOutput || '').split(/\r?\n/)) {
    const m = line.match(/\bREG_SZ\s+(COM\d+)\b/i);
    if (m) names.add(m[1].toUpperCase());
  }
  return [...names].sort(compareComPorts);
}

export function mergeSerialPorts(pnpPorts = [], regComNames = []) {
  const map = new Map();
  for (const p of pnpPorts) {
    const norm = normalizeComName(p?.portName);
    if (!norm) continue;
    if (!map.has(norm)) map.set(norm, p);
  }
  for (const rawCom of regComNames) {
    const norm = normalizeComName(rawCom);
    if (!norm || map.has(norm)) continue;
    const rec = buildPortRecord({
      portName: norm,
      displayName: `Serial Port (${norm})`,
      instanceId: '',
      manufacturer: '',
      driverName: '',
      source: 'registry',
    });
    if (rec) map.set(norm, rec);
  }
  return [...map.values()].sort(compareComPorts);
}

export function matchElectronSerialPort(portList, targetPortName) {
  const target = normalizeComName(targetPortName);
  if (!target || !Array.isArray(portList)) return null;
  for (const port of portList) {
    const candidate = normalizeComName(port?.portName);
    if (candidate && candidate === target) return port;
  }
  return null;
}

async function detectWindowsCodePage() {
  if (!cachedCodePagePromise) {
    cachedCodePagePromise = execFileAsync(
      'reg',
      ['query', CODEPAGE_REG_KEY, '/v', 'ACP'],
      { encoding: 'buffer', windowsHide: true, timeout: 3000 },
    )
      .then(({ stdout }) => {
        const text = Buffer.from(stdout).toString('utf8');
        const m = text.match(/\bACP\s+REG_SZ\s+(\d+)/i);
        return m ? Number.parseInt(m[1], 10) : 936;
      })
      .catch(() => 936);
  }
  return cachedCodePagePromise;
}

async function queryPnputilPorts(codePage) {
  try {
    const { stdout } = await execFileAsync(
      'pnputil',
      ['/enum-devices', '/class', PORTS_CLASS_GUID, '/connected', '/format', 'xml'],
      { encoding: 'buffer', windowsHide: true, timeout: 5000, maxBuffer: 4 * 1024 * 1024 },
    );
    const decoded = decodeWindowsOutput(stdout, codePage);
    if (decoded.includes('<PnpUtil')) {
      return parsePnputilXml(decoded);
    }
  } catch {
    // Older Windows 10 builds may not support /format xml; fall through to plain text.
  }

  try {
    const { stdout } = await execFileAsync(
      'pnputil',
      ['/enum-devices', '/class', PORTS_CLASS_GUID, '/connected'],
      { encoding: 'buffer', windowsHide: true, timeout: 5000, maxBuffer: 4 * 1024 * 1024 },
    );
    return parsePnputilText(decodeWindowsOutput(stdout, codePage));
  } catch {
    return [];
  }
}

async function querySerialCommRegistry() {
  try {
    const { stdout } = await execFileAsync(
      'reg',
      ['query', SERIALCOMM_REG_KEY],
      { encoding: 'buffer', windowsHide: true, timeout: 3000, maxBuffer: 1024 * 1024 },
    );
    return parseSerialCommRegistry(Buffer.from(stdout).toString('utf8'));
  } catch {
    return [];
  }
}

export async function listWindowsSerialPorts() {
  if (process.platform !== 'win32') return [];
  const codePage = await detectWindowsCodePage();
  const [pnpPorts, regComNames] = await Promise.all([
    queryPnputilPorts(codePage),
    querySerialCommRegistry(),
  ]);
  return mergeSerialPorts(pnpPorts, regComNames);
}
