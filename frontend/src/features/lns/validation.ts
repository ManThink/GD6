import type { StationCategory } from '../../api/types';

export const MAX_STATION_TEXT_BYTES = 8_192;

export type StationValidationError = 'required' | 'scheme' | 'tooLarge' | 'certificatePem' | 'privateKeyPem';
export type StationCredentialKind = 'trust' | 'crt' | 'key';
export type MqttKeepaliveError = 'integer' | 'range';

const encoder = new TextEncoder();
const CERTIFICATE_PEM = /-----BEGIN CERTIFICATE-----[\s\S]+-----END CERTIFICATE-----/;
const PRIVATE_KEY_PEM =
  /-----BEGIN (PRIVATE KEY|RSA PRIVATE KEY|EC PRIVATE KEY|ENCRYPTED PRIVATE KEY)-----[\s\S]+-----END \1-----/;

export function utf8ByteLength(value: string): number {
  return encoder.encode(value).byteLength;
}

export function validateStationUri(category: StationCategory, value: string): StationValidationError | null {
  const uri = value.trim();
  if (!uri) return 'required';
  if (utf8ByteLength(uri) > MAX_STATION_TEXT_BYTES) return 'tooLarge';
  return uri.startsWith(category === 'tc' ? 'wss://' : 'https://') ? null : 'scheme';
}

export function validateStationCredential(
  kind: StationCredentialKind,
  value: string,
  certificateAuth: boolean,
): StationValidationError | null {
  const text = value.trim();
  if (!text) return null;
  if (utf8ByteLength(text) > MAX_STATION_TEXT_BYTES) return 'tooLarge';
  if (kind === 'trust' || kind === 'crt') return CERTIFICATE_PEM.test(text) ? null : 'certificatePem';
  if (kind === 'key' && certificateAuth) return PRIVATE_KEY_PEM.test(text) ? null : 'privateKeyPem';
  return null;
}

export function parseMqttKeepalive(value: string): { value: number | null; error: MqttKeepaliveError | null } {
  if (!/^\d+$/.test(value)) return { value: null, error: 'integer' };
  const parsed = Number(value);
  if (!Number.isSafeInteger(parsed)) return { value: null, error: 'integer' };
  if (parsed < 5 || parsed > 3_600) return { value: null, error: 'range' };
  return { value: parsed, error: null };
}
