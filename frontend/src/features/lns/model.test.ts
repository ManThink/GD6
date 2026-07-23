import { describe, expect, it } from 'vitest';

import type { BridgeConfig, LoraConfig, StationConfig } from '../../api/types';
import { VENDORS, inferSelection, protocolsForVendor, selectVendor } from './model';

const lora = (uplink_driver: LoraConfig['uplink_driver']): LoraConfig => ({
  gateway_id: '5a53012a00000288', server_address: 'lns.example.com', region: 'AS923',
  serv_port_up: 1700, serv_port_down: 1700, keepalive_interval: 10, stat_interval: 30,
  push_timeout_ms: 100, beacon_period: 0, beacon_freq_hz: 0, beacon_datarate: 0,
  beacon_bw_hz: 0, beacon_power: 0, beacon_infodesc: 0,
  chan_Lora_std: { enable: false, radio: 0, if: 0, bandwidth: 250_000, spread_factor: 7 },
  chan_freqs: [], chan_radios: [0, 0, 0, 0, 1, 1, 1, 1], uplink_driver,
});

const bridge = (enabled: boolean): BridgeConfig => ({
  enabled, broker_uri: 'mqtt://broker.example.com:1883', client_id: '', username: '',
  password_set: true, qos_up: 0, qos_dn: 0, keepalive: 60, clean_session: true,
  tls: { use_bundle: true, client_auth: false, ca_present: false, cert_present: false, key_present: false },
  local_port_up: 1700, local_port_dn: 1701,
});

const station = (cupsUri = ''): StationConfig => ({
  effective_mode: cupsUri ? 'cups' : 'direct',
  tc: { uri: 'wss://lns.example.com:8887', auth: 'token', trust_set: true, crt_set: false, key_set: true },
  cups: { uri: cupsUri, auth: 'token', trust_set: true, crt_set: false, key_set: true },
});

describe('LNS vendor/protocol model', () => {
  it('uses the approved vendor mappings and excludes MQTT from ChirpStack', () => {
    expect(VENDORS).toEqual({
      thinklink: { protocols: ['tkl_mqtt', 'udp'], defaultProtocol: 'tkl_mqtt' },
      chirpstack: { protocols: ['udp', 'bs_lns'], defaultProtocol: 'udp' },
      ttn: { protocols: ['bs_cups', 'bs_lns', 'udp'], defaultProtocol: 'bs_cups' },
    });
    expect(protocolsForVendor('chirpstack')).toEqual(['udp', 'bs_lns']);
  });

  it('infers ThinkLink MQTT from pktfwd plus an enabled bridge', () => {
    expect(inferSelection({ lora: lora('pktfwd'), bridge: bridge(true), station: station(), rememberedVendor: 'ttn' }))
      .toEqual({ vendor: 'thinklink', protocol: 'tkl_mqtt' });
  });

  it('infers CUPS from cups.uri and defaults that protocol to TTN', () => {
    expect(inferSelection({ lora: lora('station'), bridge: bridge(false), station: station('https://cups.example.com') }))
      .toEqual({ vendor: 'ttn', protocol: 'bs_cups' });
    expect(selectVendor('udp', 'ttn')).toEqual({ vendor: 'ttn', protocol: 'udp' });
  });

  it('uses a remembered vendor only to disambiguate UDP and LNS', () => {
    expect(inferSelection({ lora: lora('pktfwd'), bridge: bridge(false), station: station(), rememberedVendor: 'chirpstack' }))
      .toEqual({ vendor: 'chirpstack', protocol: 'udp' });
    expect(inferSelection({ lora: lora('station'), bridge: bridge(false), station: station(), rememberedVendor: 'ttn' }))
      .toEqual({ vendor: 'ttn', protocol: 'bs_lns' });
  });

  it('preserves a shared protocol and falls back when it is incompatible', () => {
    expect(selectVendor('udp', 'chirpstack')).toEqual({ vendor: 'chirpstack', protocol: 'udp' });
    expect(selectVendor('tkl_mqtt', 'ttn')).toEqual({ vendor: 'ttn', protocol: 'bs_cups' });
  });
});
