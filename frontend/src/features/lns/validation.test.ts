import { describe, expect, it } from 'vitest';

import {
  MAX_STATION_TEXT_BYTES,
  parseMqttKeepalive,
  validateStationCredential,
  validateStationUri,
  utf8ByteLength,
} from './validation';

describe('LNS validation', () => {
  it('counts UTF-8 bytes rather than JavaScript code units at the 8192-byte boundary', () => {
    expect(utf8ByteLength('网'.repeat(2_730))).toBe(8_190);
    expect(validateStationUri('tc', `wss://${'网'.repeat(2_728)}`)).toBeNull();
    expect(utf8ByteLength('网'.repeat(2_731))).toBe(8_193);
    expect(validateStationUri('tc', `wss://${'网'.repeat(2_731)}`)).toBe('tooLarge');
    expect(MAX_STATION_TEXT_BYTES).toBe(8_192);
  });

  it('requires certificate PEM markers for trust and crt text', () => {
    expect(validateStationCredential('trust', 'plain certificate', false)).toBe('certificatePem');
    expect(validateStationCredential('crt', '-----BEGIN CERTIFICATE-----\nabc\n-----END CERTIFICATE-----', true)).toBeNull();
  });

  it('requires private-key PEM markers for certificate authentication but permits a token key', () => {
    expect(validateStationCredential('key', 'plain secret', true)).toBe('privateKeyPem');
    expect(validateStationCredential('key', '-----BEGIN PRIVATE KEY-----\nabc\n-----END PRIVATE KEY-----', true)).toBeNull();
    expect(validateStationCredential('key', '-----BEGIN RSA PRIVATE KEY-----\nabc\n-----END EC PRIVATE KEY-----', true)).toBe('privateKeyPem');
    expect(validateStationCredential('key', 'NNSXS.api-token', false)).toBeNull();
  });

  it('rejects every station field above 8192 UTF-8 bytes', () => {
    const oversized = 'a'.repeat(MAX_STATION_TEXT_BYTES + 1);
    expect(validateStationUri('cups', oversized)).toBe('tooLarge');
    expect(validateStationCredential('trust', oversized, false)).toBe('tooLarge');
    expect(validateStationCredential('crt', oversized, true)).toBe('tooLarge');
    expect(validateStationCredential('key', oversized, true)).toBe('tooLarge');
  });

  it('accepts only strict decimal MQTT keepalive integers from 5 through 3600', () => {
    expect(parseMqttKeepalive('5')).toEqual({ value: 5, error: null });
    expect(parseMqttKeepalive('3600')).toEqual({ value: 3_600, error: null });
    expect(parseMqttKeepalive('5.5')).toEqual({ value: null, error: 'integer' });
    expect(parseMqttKeepalive(' 60 ')).toEqual({ value: null, error: 'integer' });
    expect(parseMqttKeepalive('4')).toEqual({ value: null, error: 'range' });
    expect(parseMqttKeepalive('3601')).toEqual({ value: null, error: 'range' });
  });
});
