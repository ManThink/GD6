import type { BridgeConfig, LoraConfig, StationConfig, StationCategory, UplinkDriver } from '../../api/types';

export const VENDORS = {
  thinklink: { protocols: ['tkl_mqtt', 'udp'], defaultProtocol: 'tkl_mqtt' },
  chirpstack: { protocols: ['udp', 'bs_lns'], defaultProtocol: 'udp' },
  ttn: { protocols: ['bs_cups', 'bs_lns', 'udp'], defaultProtocol: 'bs_cups' },
} as const;

export type Vendor = keyof typeof VENDORS;
export type Protocol = (typeof VENDORS)[Vendor]['protocols'][number];

export const PROTO: Readonly<Record<Protocol, { driver: UplinkDriver; category?: StationCategory }>> = {
  tkl_mqtt: { driver: 'pktfwd' },
  udp: { driver: 'pktfwd' },
  bs_cups: { driver: 'station', category: 'cups' },
  bs_lns: { driver: 'station', category: 'tc' },
};

export interface Selection {
  vendor: Vendor;
  protocol: Protocol;
}

export interface InferSelectionInput {
  lora: LoraConfig;
  bridge: BridgeConfig;
  station: StationConfig;
  rememberedVendor?: string | null;
}

export function isVendor(value: unknown): value is Vendor {
  return typeof value === 'string' && Object.prototype.hasOwnProperty.call(VENDORS, value);
}

export function protocolsForVendor(vendor: Vendor): readonly Protocol[] {
  return VENDORS[vendor].protocols;
}

export function selectVendor(protocol: Protocol, vendor: Vendor): Selection {
  const supported = protocolsForVendor(vendor);
  return {
    vendor,
    protocol: supported.includes(protocol) ? protocol : VENDORS[vendor].defaultProtocol,
  };
}

export function inferSelection({ lora, bridge, station, rememberedVendor }: InferSelectionInput): Selection {
  const remembered = isVendor(rememberedVendor) ? rememberedVendor : null;
  if (lora.uplink_driver === 'station') {
    if (station.cups.uri.trim()) return { vendor: 'ttn', protocol: 'bs_cups' };
    return { vendor: remembered === 'ttn' ? 'ttn' : 'chirpstack', protocol: 'bs_lns' };
  }
  if (bridge.enabled) return { vendor: 'thinklink', protocol: 'tkl_mqtt' };
  return { vendor: remembered ?? 'thinklink', protocol: 'udp' };
}

export function driverForProtocol(protocol: Protocol): UplinkDriver {
  return PROTO[protocol].driver;
}
