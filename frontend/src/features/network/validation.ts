function ipv4ToUint(value: string): number | null {
  if (!/^\d{1,3}(?:\.\d{1,3}){3}$/.test(value)) return null;
  const octets = value.split('.').map(Number);
  if (octets.some((octet) => !Number.isInteger(octet) || octet < 0 || octet > 255)) return null;
  return octets.reduce((result, octet) => ((result << 8) | octet) >>> 0, 0);
}

export function isIPv4(value: string): boolean {
  return ipv4ToUint(value) !== null;
}

export function isContiguousMask(value: string): boolean {
  const mask = ipv4ToUint(value);
  if (mask === null || mask === 0) return false;
  const inverted = (~mask) >>> 0;
  return (inverted & (inverted + 1)) === 0;
}

export function sameSubnet(ip: string, gateway: string, mask: string): boolean {
  const ipValue = ipv4ToUint(ip);
  const gatewayValue = ipv4ToUint(gateway);
  const maskValue = ipv4ToUint(mask);
  if (ipValue === null || gatewayValue === null || maskValue === null || !isContiguousMask(mask)) return false;
  return ((ipValue & maskValue) >>> 0) === ((gatewayValue & maskValue) >>> 0);
}

export function recommendedSsid(gatewayEui: string): string {
  const normalized = gatewayEui.trim().toUpperCase();
  return normalized ? `GD6-${normalized}` : '';
}
