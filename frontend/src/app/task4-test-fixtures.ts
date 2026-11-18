import { vi } from 'vitest';

import type { GatewayApi } from '../api/endpoints';
import type { CellularStatus, GatewayStatus } from '../api/types';

const unavailable = async (): Promise<never> => {
  throw new Error('Unexpected API call');
};

export function createGatewayApiStub(overrides: Partial<GatewayApi> = {}): GatewayApi {
  return {
    token: vi.fn(() => ''),
    setToken: vi.fn(),
    onUnauthorized: vi.fn(() => () => undefined),
    login: vi.fn(unavailable),
    logout: vi.fn(unavailable),
    authState: vi.fn(unavailable),
    setPassword: vi.fn(unavailable),
    status: vi.fn(unavailable),
    getEthernet: vi.fn(unavailable),
    putEthernet: vi.fn(unavailable),
    getNtp: vi.fn(unavailable),
    putNtp: vi.fn(unavailable),
    ethernetPower: vi.fn(unavailable),
    getWifi: vi.fn(unavailable),
    putWifi: vi.fn(unavailable),
    wifiScan: vi.fn(unavailable),
    getLora: vi.fn(unavailable),
    putLora: vi.fn(unavailable),
    getStation: vi.fn(unavailable),
    putStation: vi.fn(unavailable),
    getCellular: vi.fn(unavailable),
    putCellular: vi.fn(unavailable),
    cellularStatus: vi.fn(unavailable),
    getBridge: vi.fn(unavailable),
    putBridge: vi.fn(unavailable),
    bridgeStatus: vi.fn(unavailable),
    bridgeCertPut: vi.fn(unavailable),
    bridgeCertDelete: vi.fn(unavailable),
    getRemote: vi.fn(unavailable),
    putRemote: vi.fn(unavailable),
    remoteStatus: vi.fn(unavailable),
    remoteCertPut: vi.fn(unavailable),
    remoteCertDelete: vi.fn(unavailable),
    restart: vi.fn(unavailable),
    logs: vi.fn(unavailable),
    logsClear: vi.fn(unavailable),
    logsDownload: vi.fn(unavailable),
    fsList: vi.fn(unavailable),
    fsUpload: vi.fn(unavailable),
    firmware: vi.fn(unavailable),
    firmwareUpload: vi.fn(unavailable),
    ...overrides,
  };
}

// Exact values from the approved gd6/src/js/mock.js status fixture.
export const STATUS_FIXTURE: GatewayStatus = {
  system: {
    uptime_seconds: 8_460,
    free_heap: 4_712_960,
    total_heap: 8_388_608,
    chip_model: 'ESP32-S3',
    sdk_version: 'v5.5',
    firmware: '1.4.2',
    build_date: '2026-07-02',
    model: 'GDI618',
  },
  ethernet: {
    connected: true,
    link_up: true,
    power_on: true,
    mac: '5a:53:01:2a:02:88',
    ip: '192.168.1.210',
    netmask: '255.255.255.0',
    gateway: '192.168.1.254',
    dns_main: '223.5.5.5',
    dns_backup: '114.114.114.114',
    is_dhcp: true,
    speed: '100M',
    duplex: 'FULL',
  },
  wifi_ap: {
    started: true,
    ip: '192.168.4.1',
    ssid: 'GD6-5A53012A00000288',
    channel: 1,
    connected_stations: 1,
    sta_connected: false,
    sta_ssid: '',
    sta_ip: '',
    sta_rssi: 0,
  },
  lora: {
    driver: 'pktfwd',
    running: true,
    connected: true,
    server_address: 'thinklink.manthink.cn',
    serv_port_up: 1_770,
    serv_port_down: 1_770,
    gateway_id: '5a53012a00000288',
    region: 'AS923',
  },
  spiffs: { total_bytes: 2_424_832, used_bytes: 431_104 },
};

export const CELLULAR_FIXTURE: CellularStatus = {
  modem_present: true,
  sim_state: 'ready',
  reg_state: 'home',
  rssi_dbm: -71,
  csq_raw: 20,
  signal_bars: 4,
  ber: 0,
  operator: 'China Mobile',
  access_tech: 'LTE',
  imei: '860000000000001',
  iccid: '89860000000000000001',
  apn_active: 'cmnet',
  ppp_connected: true,
  ip: '10.23.45.67',
  netmask: '255.255.255.255',
  gateway: '10.64.64.64',
};
