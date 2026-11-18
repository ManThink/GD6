export type NtpFieldError = 'required' | 'invalid' | 'duplicate';
export type NtpFields = readonly [string, string, string];
export type NtpFieldErrors = Partial<Record<0 | 1 | 2, NtpFieldError>>;

const HOSTNAME = /^(?=.{1,253}$)(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)(?:\.(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?))*$/;

function isStrictIpv4(value: string): boolean {
  const parts = value.split('.');
  if (parts.length !== 4) return false;
  return parts.every((part) => {
    if (!/^\d{1,3}$/.test(part)) return false;
    if (part.length > 1 && part.startsWith('0')) return false;
    const octet = Number(part);
    return octet <= 255;
  });
}

/** 与固件 ethernet_w5500_ntp_host_valid 同一规则：主机名或无前导零的 IPv4。 */
export function isNtpServer(value: string): boolean {
  if (value.length === 0 || value.length > 253) return false;
  if (/^[\d.]+$/.test(value)) return isStrictIpv4(value);
  return HOSTNAME.test(value);
}

export function validateNtpFields(fields: NtpFields): NtpFieldErrors {
  const errors: NtpFieldErrors = {};
  const trimmed = fields.map((field) => field.trim()) as [string, string, string];
  if (!trimmed[0]) errors[0] = 'required';
  else if (!isNtpServer(trimmed[0])) errors[0] = 'invalid';

  for (const index of [1, 2] as const) {
    const value = trimmed[index];
    if (value && !isNtpServer(value)) errors[index] = 'invalid';
  }

  const seen = new Map<string, 0 | 1 | 2>();
  for (const index of [0, 1, 2] as const) {
    const value = trimmed[index];
    if (!value || errors[index]) continue;
    const key = value.toLowerCase();
    const first = seen.get(key);
    if (first !== undefined) {
      if (!errors[first]) errors[first] = 'duplicate';
      errors[index] = 'duplicate';
    } else {
      seen.set(key, index);
    }
  }
  return errors;
}

export function ntpServersToSave(fields: NtpFields): string[] {
  return fields.map((field) => field.trim()).filter((field) => field.length > 0);
}
