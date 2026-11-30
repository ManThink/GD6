import { isValidEndpointHost, parseIpv4Cidr } from './validation';

export interface ParsedWireGuardConf {
  privateKey?: string;
  address?: string;
  listenPort?: string;
  mtu?: string;
  peerPublicKey?: string;
  presharedKey?: string;
  endpoint?: string;
  port?: string;
  allowedIps?: string[];
  persistentKeepalive?: string;
  warnings: string[];
}

export interface WireGuardConfParseResult {
  ok: boolean;
  data?: ParsedWireGuardConf;
  error?: string;
}

function stripInlineComment(line: string): string {
  const hash = line.indexOf('#');
  const semi = line.indexOf(';');
  let cut = -1;
  if (hash >= 0 && semi >= 0) cut = Math.min(hash, semi);
  else if (hash >= 0) cut = hash;
  else if (semi >= 0) cut = semi;
  return (cut >= 0 ? line.slice(0, cut) : line).trim();
}

function splitEndpoint(raw: string): { host: string; port: string } | { ipv6: true } | null {
  const trimmed = raw.trim();
  if (!trimmed) return null;
  if (trimmed.startsWith('[')) {
    return { ipv6: true };
  }
  const firstColon = trimmed.indexOf(':');
  const lastColon = trimmed.lastIndexOf(':');
  if (firstColon < 0 || firstColon !== lastColon) {
    return firstColon !== lastColon ? { ipv6: true } : null;
  }
  const host = trimmed.slice(0, lastColon).trim();
  const port = trimmed.slice(lastColon + 1).trim();
  if (!isValidEndpointHost(host) || !/^\d+$/.test(port)) return null;
  const p = Number(port);
  if (!Number.isInteger(p) || p < 1 || p > 65_535) return null;
  return { host, port: String(p) };
}

export function parseWireGuardConf(raw: string): WireGuardConfParseResult {
  if (!raw || !raw.trim()) {
    return { ok: false, error: 'wireguard.importEmpty' };
  }

  let section: '' | 'interface' | 'peer' | 'ignored_peer' = '';
  let seenInterface = false;
  let seenPeer = false;
  const parsed: ParsedWireGuardConf = { warnings: [] };
  const allowedIps: string[] = [];
  let sawAllowedIps = false;

  for (const rawLine of raw.split(/\r?\n/)) {
    const line = stripInlineComment(rawLine);
    if (!line) continue;

    if (line.startsWith('[') && line.endsWith(']')) {
      const name = line.slice(1, -1).trim().toLowerCase();
      if (name === 'interface') {
        section = 'interface';
        seenInterface = true;
      } else if (name === 'peer') {
        if (seenPeer) {
          section = 'ignored_peer';
          if (!parsed.warnings.includes('wireguard.importMultiPeerIgnored')) {
            parsed.warnings.push('wireguard.importMultiPeerIgnored');
          }
        } else {
          section = 'peer';
          seenPeer = true;
        }
      } else {
        section = '';
      }
      continue;
    }

    const eq = line.indexOf('=');
    if (eq <= 0) continue;
    const key = line.slice(0, eq).trim().toLowerCase();
    const val = line.slice(eq + 1).trim();
    if (!val) continue;

    if (section === 'interface') {
      if (key === 'privatekey') {
        parsed.privateKey = val;
      } else if (key === 'address') {
        const parts = val.split(',').map((s) => s.trim()).filter(Boolean);
        let picked: string | undefined;
        let skippedV6 = false;
        for (const part of parts) {
          if (part.includes(':')) {
            skippedV6 = true;
            continue;
          }
          const cidr = parseIpv4Cidr(part, { allowZeroPrefix: false });
          if (cidr && !picked) picked = cidr.normalized;
        }
        if (picked) parsed.address = picked;
        if (skippedV6 && !parsed.warnings.includes('wireguard.importIpv6Skipped')) {
          parsed.warnings.push('wireguard.importIpv6Skipped');
        }
      } else if (key === 'listenport') {
        if (/^\d+$/.test(val)) parsed.listenPort = val;
      } else if (key === 'mtu') {
        if (/^\d+$/.test(val)) parsed.mtu = val;
      }
    } else if (section === 'peer') {
      if (key === 'publickey') {
        parsed.peerPublicKey = val;
      } else if (key === 'presharedkey') {
        parsed.presharedKey = val;
      } else if (key === 'endpoint') {
        const ep = splitEndpoint(val);
        if (ep && 'ipv6' in ep) {
          if (!parsed.warnings.includes('wireguard.importIpv6Skipped')) {
            parsed.warnings.push('wireguard.importIpv6Skipped');
          }
        } else if (ep) {
          parsed.endpoint = ep.host;
          parsed.port = ep.port;
        }
      } else if (key === 'allowedips') {
        sawAllowedIps = true;
        const parts = val.split(',').map((s) => s.trim()).filter(Boolean);
        let skippedV6 = false;
        for (const part of parts) {
          if (part.includes(':')) {
            skippedV6 = true;
            continue;
          }
          const cidr = parseIpv4Cidr(part, { allowZeroPrefix: true });
          if (cidr && !allowedIps.includes(cidr.normalized)) {
            allowedIps.push(cidr.normalized);
          }
        }
        if (skippedV6 && !parsed.warnings.includes('wireguard.importIpv6Skipped')) {
          parsed.warnings.push('wireguard.importIpv6Skipped');
        }
      } else if (key === 'persistentkeepalive') {
        if (/^\d+$/.test(val)) parsed.persistentKeepalive = val;
      }
    }
  }

  if (!seenInterface && !seenPeer) {
    return { ok: false, error: 'wireguard.importInvalidFormat' };
  }
  if (sawAllowedIps && allowedIps.length > 0) {
    parsed.allowedIps = allowedIps.slice(0, 8);
    if (allowedIps.length > 8) {
      parsed.warnings.push('wireguard.importAllowedIpsTruncated');
    }
  }

  return { ok: true, data: parsed };
}
