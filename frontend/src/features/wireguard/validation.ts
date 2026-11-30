export const WG_KEY_RE = /^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw048]=$/;

const IPV4_RE = /^(?:0|[1-9]\d{0,2})(?:\.(?:0|[1-9]\d{0,2})){3}$/;
const HOST_LABEL_RE = /^[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?$/;

export function isValidWireGuardKey(value: string): boolean {
  return WG_KEY_RE.test(value.trim());
}

export function isValidIpv4(value: string): boolean {
  if (!IPV4_RE.test(value)) return false;
  return value.split('.').every((part) => Number(part) <= 255);
}

export function parseIpv4Cidr(
  raw: string,
  options: { allowZeroPrefix: boolean },
): { ip: string; prefix: number; normalized: string } | null {
  const trimmed = raw.trim();
  if (!trimmed) return null;
  const slash = trimmed.indexOf('/');
  const ip = slash >= 0 ? trimmed.slice(0, slash) : trimmed;
  if (!isValidIpv4(ip)) return null;

  let prefix = 32;
  if (slash >= 0) {
    const p = trimmed.slice(slash + 1);
    if (!/^(?:0|[1-9]\d?)$/.test(p)) return null;
    prefix = Number(p);
    if (prefix > 32) return null;
  }
  if (!options.allowZeroPrefix && prefix === 0) return null;
  return { ip, prefix, normalized: `${ip}/${prefix}` };
}

export function isValidLocalAddress(raw: string): boolean {
  const parsed = parseIpv4Cidr(raw, { allowZeroPrefix: false });
  if (!parsed) return false;
  const [a = 0, b = 0, c = 0, d = 0] = parsed.ip.split('.').map(Number);
  if (a === 0 && b === 0 && c === 0 && d === 0) return false;
  if (a === 127 || a >= 224) return false;
  return true;
}

export function isValidEndpointHost(raw: string): boolean {
  const host = raw.trim();
  if (!host || host.length > 128) return false;
  if (/^[0-9.]+$/.test(host)) {
    return isValidIpv4(host) && host !== '0.0.0.0';
  }
  const labels = host.split('.');
  return labels.length >= 1 && labels.every((label) => HOST_LABEL_RE.test(label));
}

export function parseAllowedIpsText(raw: string): { cidrs: string[]; invalid: string[]; duplicate: string[] } {
  const items = raw
    .split(/[,\n\r]+/)
    .map((item) => item.trim())
    .filter(Boolean);
  const cidrs: string[] = [];
  const invalid: string[] = [];
  const duplicate: string[] = [];
  const seen = new Set<string>();

  for (const item of items) {
    const parsed = parseIpv4Cidr(item, { allowZeroPrefix: true });
    if (!parsed) {
      invalid.push(item);
      continue;
    }
    const [a = 0, b = 0, c = 0, d = 0] = parsed.ip.split('.').map(Number);
    const ipInt = (((a << 24) >>> 0) | (b << 16) | (c << 8) | d) >>> 0;
    const maskInt = parsed.prefix === 0 ? 0 : (0xffffffff << (32 - parsed.prefix)) >>> 0;
    const netInt = (ipInt & maskInt) >>> 0;
    const canonical = `${(netInt >>> 24) & 255}.${(netInt >>> 16) & 255}.${(netInt >>> 8) & 255}.${netInt & 255}/${parsed.prefix}`;
    if (seen.has(canonical)) {
      duplicate.push(canonical);
      continue;
    }
    seen.add(canonical);
    cidrs.push(canonical);
  }
  return { cidrs, invalid, duplicate };
}

export function isFullTunnelCidrs(cidrs: readonly string[]): boolean {
  return cidrs.some((cidr) => cidr.trim() === '0.0.0.0/0');
}

export interface WireGuardFormInput {
  enabled: boolean;
  privateKey: string;
  privateKeySet: boolean;
  address: string;
  listenPort: string;
  mtu: string;
  peerPublicKey: string;
  presharedKey: string;
  endpoint: string;
  port: string;
  allowedIpsText: string;
  persistentKeepalive: string;
}

export type WireGuardFieldErrorKey =
  | 'privateKey'
  | 'address'
  | 'listenPort'
  | 'mtu'
  | 'peerPublicKey'
  | 'presharedKey'
  | 'endpoint'
  | 'port'
  | 'allowedIps'
  | 'persistentKeepalive';

export type WireGuardFieldErrors = Partial<Record<WireGuardFieldErrorKey, string>>;

function parseInteger(raw: string, min: number, max: number): number | null {
  const trimmed = raw.trim();
  if (!/^\d+$/.test(trimmed)) return null;
  const val = Number(trimmed);
  return Number.isInteger(val) && val >= min && val <= max ? val : null;
}

export function validateWireGuardForm(form: WireGuardFormInput): {
  errors: WireGuardFieldErrors;
  listenPort: number;
  mtu: number;
  port: number;
  persistentKeepalive: number;
  allowedIps: string[];
} {
  const errors: WireGuardFieldErrors = {};

  const priv = form.privateKey.trim();
  if (priv && !isValidWireGuardKey(priv)) {
    errors.privateKey = 'wireguard.errInvalidKey';
  } else if (form.enabled && !priv && !form.privateKeySet) {
    errors.privateKey = 'validation.required';
  }

  const addr = form.address.trim();
  if (addr && !isValidLocalAddress(addr)) {
    errors.address = 'wireguard.errInvalidAddress';
  } else if (form.enabled && !addr) {
    errors.address = 'validation.required';
  }

  const listenPort = parseInteger(form.listenPort || '0', 0, 65_535);
  if (listenPort === null) {
    errors.listenPort = 'wireguard.errListenPort';
  }

  const mtu = parseInteger(form.mtu, 1_280, 1_420);
  if (mtu === null) {
    errors.mtu = 'wireguard.errMtu';
  }

  const peerPub = form.peerPublicKey.trim();
  if (peerPub && !isValidWireGuardKey(peerPub)) {
    errors.peerPublicKey = 'wireguard.errInvalidKey';
  } else if (form.enabled && !peerPub) {
    errors.peerPublicKey = 'validation.required';
  }

  const psk = form.presharedKey.trim();
  if (psk && !isValidWireGuardKey(psk)) {
    errors.presharedKey = 'wireguard.errInvalidKey';
  }

  const endpoint = form.endpoint.trim();
  if (endpoint && !isValidEndpointHost(endpoint)) {
    errors.endpoint = 'wireguard.errInvalidEndpoint';
  } else if (form.enabled && !endpoint) {
    errors.endpoint = 'validation.required';
  }

  const port = parseInteger(form.port, 1, 65_535);
  if (port === null) {
    errors.port = 'validation.invalidPort';
  }

  const ka = parseInteger(form.persistentKeepalive || '0', 0, 65_535);
  if (ka === null || (ka !== 0 && ka < 5)) {
    errors.persistentKeepalive = 'wireguard.errKeepalive';
  }

  const parsedAllowed = parseAllowedIpsText(form.allowedIpsText);
  if (parsedAllowed.invalid.length > 0) {
    errors.allowedIps = 'wireguard.errInvalidAllowedIps';
  } else if (parsedAllowed.duplicate.length > 0) {
    errors.allowedIps = 'wireguard.errDuplicateAllowedIps';
  } else if (parsedAllowed.cidrs.length > 8) {
    errors.allowedIps = 'wireguard.errTooManyAllowedIps';
  } else if (form.enabled && parsedAllowed.cidrs.length === 0) {
    errors.allowedIps = 'validation.required';
  }

  return {
    errors,
    listenPort: listenPort ?? 0,
    mtu: mtu ?? 1420,
    port: port ?? 51820,
    persistentKeepalive: ka ?? 25,
    allowedIps: parsedAllowed.cidrs,
  };
}
