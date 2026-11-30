import { createElement } from 'react';
import { render, screen } from '@testing-library/react';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiClient } from './client';
import { ApiProvider, useApi } from './context';
import { createGatewayApi } from './endpoints';
import type { StationAuth } from './types';

const stationServerAuth: StationAuth = 'server';

const operations = [
  ['POST', '/api/login'], ['POST', '/api/logout'], ['GET', '/api/auth/state'], ['PUT', '/api/password'],
  ['GET', '/api/status'], ['GET', '/api/device/info'],
  ['GET', '/api/ethernet'], ['PUT', '/api/ethernet'], ['POST', '/api/ethernet/power'],
  ['GET', '/api/ntp'], ['PUT', '/api/ntp'],
  ['GET', '/api/wifi'], ['PUT', '/api/wifi'], ['GET', '/api/wifi/scan'],
  ['GET', '/api/lora'], ['PUT', '/api/lora'],
  ['GET', '/api/station'], ['PUT', '/api/station'],
  ['GET', '/api/cellular'], ['PUT', '/api/cellular'], ['GET', '/api/cellular/status'],
  ['GET', '/api/wireguard'], ['PUT', '/api/wireguard'], ['GET', '/api/wireguard/status'], ['POST', '/api/wireguard/keygen'],
  ['GET', '/api/mqtt_bridge'], ['PUT', '/api/mqtt_bridge'], ['GET', '/api/mqtt_bridge/status'],
  ['POST', '/api/mqtt_bridge/cert?kind=ca'], ['DELETE', '/api/mqtt_bridge/cert?kind=ca'],
  ['GET', '/api/remote_config'], ['PUT', '/api/remote_config'], ['GET', '/api/remote_config/status'],
  ['POST', '/api/remote_config/cert?kind=ca'], ['DELETE', '/api/remote_config/cert?kind=ca'],
  ['POST', '/api/restart'],
  ['GET', '/api/logs?after=0&max=200'], ['DELETE', '/api/logs'], ['GET', '/api/logs/download'],
  ['GET', '/api/fs'], ['POST', '/api/fs/upload?path=web%2Findex.html'],
  ['GET', '/api/firmware'], ['POST', '/api/firmware/upload'],
] as const;

describe('createGatewayApi', () => {
  let client: ApiClient;

  beforeEach(() => {
    localStorage.clear();
    client = new ApiClient();
  });

  it('exposes the exact 43 firmware operations', async () => {
    const request = vi.spyOn(client, 'request').mockResolvedValue({} as never);
    const upload = vi.spyOn(client, 'upload').mockResolvedValue({} as never);
    const api = createGatewayApi(client);
    const bytes = new ArrayBuffer(2);
    const progress = vi.fn();
    const fsController = new AbortController();
    const firmwareController = new AbortController();

    await api.login('password');
    await api.logout();
    await api.authState();
    await api.setPassword('current-password', 'new-password');
    await api.status();
    await api.deviceInfo();
    await api.getEthernet();
    await api.putEthernet({ is_dhcp: true });
    await api.ethernetPower('cycle');
    await api.getNtp();
    await api.putNtp({ servers: ['ntp.aliyun.com'] });
    await api.getWifi();
    await api.putWifi({ enabled: true });
    await api.wifiScan();
    await api.getLora();
    await api.putLora({ uplink_driver: 'pktfwd' });
    await api.getStation();
    await api.putStation({ tc: { uri: 'wss://router.example' } });
    await api.getCellular();
    await api.putCellular({ enabled: true });
    await api.cellularStatus();
    await api.getWireGuard();
    await api.putWireGuard({ enabled: false });
    await api.wireguardStatus();
    await api.wireguardKeygen();
    await api.getBridge();
    await api.putBridge({ enabled: true });
    await api.bridgeStatus();
    await api.bridgeCertPut('ca', bytes);
    await api.bridgeCertDelete('ca');
    await api.getRemote();
    await api.putRemote({ enabled: true });
    await api.remoteStatus();
    await api.remoteCertPut('ca', bytes);
    await api.remoteCertDelete('ca');
    await api.restart('system');
    await api.logs(0, 200);
    await api.logsClear();
    await api.logsDownload();
    await api.fsList();
    await api.fsUpload('web/index.html', bytes, progress, fsController.signal);
    await api.firmware();
    await api.firmwareUpload(bytes, progress, firmwareController.signal);

    const requestOperations = request.mock.calls.map(([options], index) => ({
      order: request.mock.invocationCallOrder[index]!,
      operation: [options.method, options.path] as const,
    }));
    const uploadOperations = upload.mock.calls.map(([options], index) => ({
      order: upload.mock.invocationCallOrder[index]!,
      operation: ['POST', options.path] as const,
    }));
    const actual = [...requestOperations, ...uploadOperations]
      .sort((left, right) => left.order - right.order)
      .map(({ operation }) => operation);

    expect(actual).toEqual(operations);
    expect(request.mock.calls[0]![0].json).toEqual({ password: 'password' });
    expect(request.mock.calls[3]![0].json).toEqual({
      current_password: 'current-password',
      new_password: 'new-password',
    });
    expect(request.mock.calls[8]![0].json).toEqual({ action: 'cycle' });
    expect(request.mock.calls[28]![0].body).toBe(bytes);
    expect(request.mock.calls[35]![0].json).toEqual({ type: 'system' });
    expect(request.mock.calls[38]![0].responseType).toBe('blob');
    expect(upload.mock.calls[0]![0]).toMatchObject({ data: bytes, onProgress: progress, signal: fsController.signal });
    expect(upload.mock.calls[1]![0]).toMatchObject({ data: bytes, onProgress: progress, signal: firmwareController.signal });
  });

  it('fetches public device info without requiring a stored token', async () => {
    const payload = {
      model: 'GD618',
      gateway_id: '5a53012a00000288',
      mac: '5a:53:01:2a:02:88',
      firmware: '1.1.4',
      build_date: 'Nov 27 2026 10:30:00',
      chip_model: 'ESP32-S3',
      region: 'AS923',
      driver: 'pktfwd' as const,
      uptime_seconds: 120,
      sdk_version: 'v5.5.3',
    };
    const fetchMock = vi.spyOn(globalThis, 'fetch').mockResolvedValue(
      new Response(JSON.stringify(payload), {
        status: 200,
        headers: { 'Content-Type': 'application/json' },
      }),
    );
    const controller = new AbortController();
    const api = createGatewayApi(client);

    const info = await api.deviceInfo(controller.signal);

    expect(info).toEqual(payload);
    expect(fetchMock).toHaveBeenCalledTimes(1);
    const [path, init] = fetchMock.mock.calls[0]!;
    expect(path).toBe('/api/device/info');
    expect(init?.method).toBe('GET');
    expect(init?.signal).toBe(controller.signal);
    expect((init?.headers as Headers).has('Authorization')).toBe(false);
    fetchMock.mockRestore();
  });

  it('uses the same certificate helpers for every certificate kind', async () => {
    const request = vi.spyOn(client, 'request').mockResolvedValue({} as never);
    vi.spyOn(client, 'upload').mockResolvedValue({} as never);
    const api = createGatewayApi(client);
    const bytes = new ArrayBuffer(1);

    await api.bridgeCertPut('cert', bytes);
    await api.bridgeCertDelete('key');
    await api.remoteCertPut('key', bytes);
    await api.remoteCertDelete('cert');

    expect(request.mock.calls.map(([options]) => [options.method, options.path])).toEqual([
      ['POST', '/api/mqtt_bridge/cert?kind=cert'],
      ['DELETE', '/api/mqtt_bridge/cert?kind=key'],
      ['POST', '/api/remote_config/cert?kind=key'],
      ['DELETE', '/api/remote_config/cert?kind=cert'],
    ]);
  });

  it('omits blank configuration secrets from password and certificate bodies', async () => {
    const request = vi.spyOn(client, 'request').mockResolvedValue({} as never);
    vi.spyOn(client, 'upload').mockResolvedValue({} as never);
    const api = createGatewayApi(client);
    const wifi = {
      enabled: true,
      password: '',
      sta: { enabled: true, ssid: 'office', password: '' },
    };
    const station = {
      tc: { uri: 'wss://router.example', trust: '', crt: '', key: '' },
      cups: { uri: 'https://cups.example', trust: 'CA', crt: '', key: '' },
    };

    await api.putWifi(wifi);
    await api.putCellular({ password: '', pin: '', apn: 'cmnet' });
    await api.putBridge({ password: '', username: 'bridge-user' });
    await api.putRemote({ password: '', username: 'remote-user' });
    await api.putStation(station);

    expect(request.mock.calls.map(([options]) => options.json)).toEqual([
      { enabled: true, sta: { enabled: true, ssid: 'office' } },
      { apn: 'cmnet' },
      { username: 'bridge-user' },
      { username: 'remote-user' },
      {
        tc: { uri: 'wss://router.example' },
        cups: { uri: 'https://cups.example', trust: 'CA' },
      },
    ]);
    expect(wifi).toEqual({
      enabled: true,
      password: '',
      sta: { enabled: true, ssid: 'office', password: '' },
    });
    expect(station).toEqual({
      tc: { uri: 'wss://router.example', trust: '', crt: '', key: '' },
      cups: { uri: 'https://cups.example', trust: 'CA', crt: '', key: '' },
    });
  });

  it('models the firmware server-auth station state', () => {
    expect(stationServerAuth).toBe('server');
  });

  it('forwards session methods to the client token store', () => {
    const api = createGatewayApi(client);
    const unauthorized = vi.fn();

    api.setToken('shared-token');
    const unsubscribe = api.onUnauthorized(unauthorized);

    expect(api.token()).toBe('shared-token');
    expect(client.token()).toBe('shared-token');
    expect(unsubscribe).toEqual(expect.any(Function));
    api.setToken(null);
    expect(api.token()).toBe('');
  });

  it('provides the typed gateway API through React context', () => {
    const api = createGatewayApi(client);
    api.setToken('context-token');
    function Consumer() {
      return createElement('span', null, useApi().token());
    }

    render(createElement(ApiProvider, { api }, createElement(Consumer)));

    expect(screen.getByText('context-token')).toBeInTheDocument();
  });
});
