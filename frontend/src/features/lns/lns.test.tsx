import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { BridgeConfig, BridgeStatus, LoraConfig, StationConfig } from '../../api/types';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { catalogs, type Language } from '../../i18n/catalog';
import { I18nProvider } from '../../i18n/I18nProvider';
import { LnsPage } from './LnsPage';

const LORA: LoraConfig = {
  gateway_id: '5a53012a00000288', server_address: 'udp.example.com', region: 'AS923',
  serv_port_up: 1700, serv_port_down: 1700, keepalive_interval: 10, stat_interval: 30,
  push_timeout_ms: 100, beacon_period: 0, beacon_freq_hz: 0, beacon_datarate: 0,
  beacon_bw_hz: 0, beacon_power: 0, beacon_infodesc: 0,
  chan_Lora_std: { enable: false, radio: 0, if: 0, bandwidth: 250_000, spread_factor: 7 },
  chan_freqs: [], chan_radios: [0, 0, 0, 0, 1, 1, 1, 1], uplink_driver: 'pktfwd',
};

const BRIDGE: BridgeConfig = {
  enabled: true, broker_uri: 'mqtt://broker.example.com:1883', client_id: 'gateway', username: 'tenant',
  password_set: true, qos_up: 0, qos_dn: 1, keepalive: 60, clean_session: true,
  tls: { use_bundle: false, client_auth: false, ca_present: false, cert_present: false, key_present: false },
  local_port_up: 1700, local_port_dn: 1701,
};

const STATION: StationConfig = {
  effective_mode: 'direct',
  tc: { uri: 'wss://lns.example.com:8887', auth: 'token', trust_set: true, crt_set: false, key_set: true },
  cups: { uri: '', auth: 'token', trust_set: false, crt_set: false, key_set: false },
};

const BRIDGE_STATUS: BridgeStatus = {
  enabled: true, broker_connected: true, broker_uri: 'mqtt://broker.example.com:1883',
  last_disconnect_reason: '', uptime_s: 20, rx_uplink_count: 1, tx_publish_count: 1,
  publish_error_count: 0, rx_subscribe_count: 2, tx_pullresp_count: 2,
  last_uplink_ms: 0, last_downlink_ms: 0,
};

function apiFor(overrides: Partial<GatewayApi> = {}): GatewayApi {
  return createGatewayApiStub({
    getLora: vi.fn(async () => LORA), getBridge: vi.fn(async () => BRIDGE),
    getStation: vi.fn(async () => STATION), putLora: vi.fn(async () => ({ applied: true })),
    putBridge: vi.fn(async () => ({ applied: true })), putStation: vi.fn(async () => ({ applied: true })),
    bridgeStatus: vi.fn(async () => BRIDGE_STATUS), bridgeCertPut: vi.fn(async () => ({ uploaded: true })),
    bridgeCertDelete: vi.fn(async () => ({ deleted: true })), ...overrides,
  });
}

function Providers({ api, children, language = 'en' }: { api: GatewayApi; children: ReactNode; language?: Language }) {
  return <ApiProvider api={api}><I18nProvider initialLanguage={language}><ToastProvider durationMs={60_000}><DialogProvider>{children}</DialogProvider></ToastProvider></I18nProvider></ApiProvider>;
}

function renderPage(api: GatewayApi, language: Language = 'en') {
  return render(<Providers api={api} language={language}><LnsPage /></Providers>);
}

describe('LnsPage', () => {
  afterEach(() => { cleanup(); vi.useRealTimers(); localStorage.clear(); });

  it('loads LoRa, bridge and station concurrently and keeps vendor/protocol in one four-column row', async () => {
    const resolvers: Array<() => void> = [];
    const gate = () => new Promise<void>((resolve) => resolvers.push(resolve));
    const getLora = vi.fn(async () => { await gate(); return LORA; });
    const getBridge = vi.fn(async () => { await gate(); return BRIDGE; });
    const getStation = vi.fn(async () => { await gate(); return STATION; });
    renderPage(apiFor({ getLora, getBridge, getStation }));
    expect(getLora).toHaveBeenCalledOnce();
    expect(getBridge).toHaveBeenCalledOnce();
    expect(getStation).toHaveBeenCalledOnce();
    resolvers.forEach((resolve) => resolve());
    const vendor = await screen.findByRole('combobox', { name: 'Vendor' });
    const protocol = screen.getByRole('combobox', { name: 'Protocol' });
    expect(vendor.closest('.lns-selector-grid')).toBe(protocol.closest('.lns-selector-grid'));
    expect(vendor.closest('.lns-selector-grid')).toHaveClass('wc-form4');
  });

  it('validates first, saves the target panel, disables conflicts, and switches the driver last', async () => {
    const order: string[] = [];
    const putLora = vi.fn(async (body) => { order.push('lora:' + ('uplink_driver' in body ? 'driver' : 'panel')); return { applied: true }; });
    const putStation = vi.fn(async () => { order.push('station:target'); return { applied: true }; });
    const putBridge = vi.fn(async (body) => { order.push(body.enabled === false ? 'bridge:disable' : 'bridge:target'); return { applied: true }; });
    const user = userEvent.setup();
    renderPage(apiFor({ putLora, putStation, putBridge }));
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Vendor' }), 'ttn');
    await user.type(screen.getByRole('textbox', { name: 'CUPS address' }), 'https://cups.example.com');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    expect(putLora).not.toHaveBeenCalled();
    expect(screen.getByRole('dialog')).toHaveTextContent('interrupt LoRa forwarding');
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Switch driver' }));
    await waitFor(() => expect(putStation).toHaveBeenCalledOnce());
    expect(order).toEqual(['station:target', 'bridge:disable', 'lora:driver']);
  });

  it('omits a blank MQTT password from putBridge', async () => {
    const api = apiFor();
    const user = userEvent.setup();
    renderPage(api);
    await user.click(await screen.findByRole('button', { name: 'Save and apply' }));
    await waitFor(() => expect(api.putBridge).toHaveBeenCalledOnce());
    const body = vi.mocked(api.putBridge).mock.calls[0]?.[0];
    expect(body).not.toHaveProperty('password');
    expect(body).toMatchObject({ enabled: true, broker_uri: BRIDGE.broker_uri });
  });

  it('saves only Semtech UDP fields through putLora', async () => {
    const api = apiFor({ getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })) });
    const user = userEvent.setup();
    renderPage(api);
    await user.click(await screen.findByRole('button', { name: 'Save and apply' }));
    await waitFor(() => expect(api.putLora).toHaveBeenCalledOnce());
    expect(vi.mocked(api.putLora).mock.calls[0]?.[0]).toEqual({
      server_address: LORA.server_address,
      serv_port_up: LORA.serv_port_up,
      serv_port_down: LORA.serv_port_down,
      keepalive_interval: LORA.keepalive_interval,
      stat_interval: LORA.stat_interval,
      push_timeout_ms: LORA.push_timeout_ms,
    });
    expect(api.putBridge).not.toHaveBeenCalled();
  });

  it('saves UDP target settings before disabling an active MQTT bridge', async () => {
    const order: string[] = [];
    const putLora = vi.fn(async () => { order.push('udp:target'); return { applied: true }; });
    const putBridge = vi.fn(async () => { order.push('bridge:disable'); return { applied: true }; });
    const user = userEvent.setup();
    renderPage(apiFor({ putLora, putBridge }));
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Protocol' }), 'udp');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await waitFor(() => expect(putBridge).toHaveBeenCalledOnce());
    expect(order).toEqual(['udp:target', 'bridge:disable']);
  });

  it('reports partial application when UDP target saves but bridge deactivation fails', async () => {
    const putLora = vi.fn(async () => ({ applied: true }));
    const putBridge = vi.fn(async () => { throw new Error('bridge still active'); });
    const user = userEvent.setup();
    renderPage(apiFor({ putLora, putBridge }));
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Protocol' }), 'udp');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('partially saved');
    expect(alert).toHaveTextContent('bridge still active');
    expect(alert).not.toHaveTextContent('LoRaWAN NS saved');
  });

  it('shows a field-level keepalive error and performs zero writes for invalid MQTT input', async () => {
    const api = apiFor();
    const user = userEvent.setup();
    renderPage(api);
    const keepalive = await screen.findByRole('textbox', { name: 'Keepalive (s)' });
    await user.clear(keepalive);
    await user.type(keepalive, '5.5');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    expect(keepalive).toHaveAttribute('aria-invalid', 'true');
    expect(screen.getByText('Enter a whole decimal number')).toHaveAttribute('role', 'alert');
    expect(api.putBridge).not.toHaveBeenCalled();
    expect(api.putLora).not.toHaveBeenCalled();
    expect(api.putStation).not.toHaveBeenCalled();
  });

  it('rejects certificate files larger than 16 KiB without uploading', async () => {
    const api = apiFor();
    renderPage(api);
    const field = await screen.findByRole('group', { name: 'CA certificate' });
    const input = within(field).getByTestId('upload-input');
    fireEvent.change(input, { target: { files: [new File([new Uint8Array(16 * 1024 + 1)], 'large.pem')] } });
    expect(await screen.findByRole('alert')).toHaveTextContent('16 KiB');
    expect(api.bridgeCertPut).not.toHaveBeenCalled();
  });

  it('uploads a valid certificate and confirms its impact before deletion', async () => {
    const api = apiFor({ getBridge: vi.fn(async () => ({ ...BRIDGE, tls: { ...BRIDGE.tls, ca_present: true } })) });
    const user = userEvent.setup();
    renderPage(api);
    const field = await screen.findByRole('group', { name: 'CA certificate' });
    const file = new File(['certificate'], 'ca.pem', { type: 'text/plain' });
    Object.defineProperty(file, 'arrayBuffer', { value: vi.fn(async () => new TextEncoder().encode('certificate').buffer) });
    fireEvent.change(within(field).getByTestId('upload-input'), { target: { files: [file] } });
    await waitFor(() => expect(api.bridgeCertPut).toHaveBeenCalledOnce());
    expect(vi.mocked(api.bridgeCertPut).mock.calls[0]?.[0]).toBe('ca');
    expect(vi.mocked(api.bridgeCertPut).mock.calls[0]?.[1].byteLength).toBe(11);

    await user.click(within(field).getByRole('button', { name: 'Delete' }));
    expect(api.bridgeCertDelete).not.toHaveBeenCalled();
    expect(screen.getByRole('dialog')).toHaveTextContent('MQTT handshake fail');
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Delete' }));
    await waitFor(() => expect(api.bridgeCertDelete).toHaveBeenCalledWith('ca'));
  });

  it('stores only the explicit vendor and never stores password or backend configuration', async () => {
    const user = userEvent.setup();
    renderPage(apiFor());
    await user.type(await screen.findByLabelText('Password'), 'top-secret');
    await user.selectOptions(screen.getByRole('combobox', { name: 'Vendor' }), 'chirpstack');
    expect(localStorage.length).toBe(1);
    expect(localStorage.getItem('gd6.vendor')).toBe('chirpstack');
    expect(JSON.stringify(localStorage)).not.toContain('top-secret');
  });

  it('keeps existing BasicStation credential files when credential text is blank', async () => {
    const api = apiFor({
      getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })),
      getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })),
    });
    const user = userEvent.setup();
    renderPage(api);
    await user.click(await screen.findByRole('button', { name: 'Save and apply' }));
    await waitFor(() => expect(api.putStation).toHaveBeenCalledOnce());
    expect(vi.mocked(api.putStation).mock.calls[0]?.[0]).toEqual({ tc: { uri: STATION.tc.uri } });
  });

  it('requires confirmation before clearing CUPS while switching to direct LNS', async () => {
    const cupsStation: StationConfig = {
      ...STATION, effective_mode: 'cups',
      cups: { ...STATION.cups, uri: 'https://cups.example.com' },
    };
    const api = apiFor({ getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })), getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })), getStation: vi.fn(async () => cupsStation) });
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Protocol' }), 'bs_lns');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    expect(api.putStation).not.toHaveBeenCalled();
    expect(screen.getByRole('dialog')).toHaveTextContent('clear the current CUPS address');
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear CUPS' }));
    await waitFor(() => expect(api.putStation).toHaveBeenCalledTimes(2));
    expect(vi.mocked(api.putStation).mock.calls.map(([body]) => body)).toEqual([
      { tc: { uri: STATION.tc.uri } }, { cups: { uri: '' } },
    ]);
  });

  it('keeps the active CUPS mode intact when saving the new direct-LNS target fails', async () => {
    const cupsStation: StationConfig = {
      ...STATION, effective_mode: 'cups', cups: { ...STATION.cups, uri: 'https://cups.example.com' },
    };
    const putStation = vi.fn(async () => { throw new Error('tc credentials rejected'); });
    const api = apiFor({
      getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })),
      getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })), getStation: vi.fn(async () => cupsStation), putStation,
    });
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Protocol' }), 'bs_lns');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear CUPS' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('tc credentials rejected');
    expect(putStation).toHaveBeenCalledTimes(1);
    expect(putStation).toHaveBeenCalledWith({ tc: { uri: STATION.tc.uri } });
  });

  it('reports partial application when direct-LNS target saves but final CUPS clearing fails', async () => {
    const cupsStation: StationConfig = {
      ...STATION, effective_mode: 'cups', cups: { ...STATION.cups, uri: 'https://cups.example.com' },
    };
    const putStation = vi.fn()
      .mockResolvedValueOnce({ applied: true })
      .mockRejectedValueOnce(new Error('cups clear failed'));
    const api = apiFor({
      getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })),
      getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })), getStation: vi.fn(async () => cupsStation), putStation,
    });
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Protocol' }), 'bs_lns');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear CUPS' }));
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('partially saved');
    expect(alert).toHaveTextContent('cups clear failed');
  });

  it('does not save an invalid BasicStation URI scheme', async () => {
    const api = apiFor({
      getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })),
      getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })),
    });
    const user = userEvent.setup();
    renderPage(api);
    const uri = await screen.findByRole('textbox', { name: 'LNS address' });
    await user.clear(uri);
    await user.type(uri, 'https://not-a-websocket.example.com');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    expect(api.putStation).not.toHaveBeenCalled();
    expect(await screen.findByRole('alert')).toHaveTextContent('wss://');
  });

  it('rejects manual non-PEM certificate credentials with a field-level error and zero writes', async () => {
    const api = apiFor({
      getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })),
      getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })),
    });
    const user = userEvent.setup();
    renderPage(api);
    const trust = await screen.findByRole('textbox', { name: 'CA trust certificate (PEM)' });
    await user.type(trust, 'plain certificate');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    expect(trust).toHaveAttribute('aria-invalid', 'true');
    expect(screen.getByText('Enter a complete certificate PEM block')).toHaveAttribute('role', 'alert');
    expect(api.putStation).not.toHaveBeenCalled();
    expect(api.putBridge).not.toHaveBeenCalled();
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('applies the same PEM validation to a dropped BasicStation credential file', async () => {
    const api = apiFor({
      getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })),
      getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false })),
    });
    renderPage(api);
    const trust = await screen.findByRole('textbox', { name: 'CA trust certificate (PEM)' });
    const file = new File(['plain certificate'], 'trust.pem', { type: 'text/plain' });
    Object.defineProperty(file, 'text', { value: vi.fn(async () => 'plain certificate') });
    fireEvent.drop(trust, { dataTransfer: { files: [file] } });
    expect(await screen.findByText('Enter a complete certificate PEM block')).toHaveAttribute('role', 'alert');
    expect(trust).toHaveValue('');
  });

  it('reports partial application when the final driver switch fails after target persistence', async () => {
    const putLora = vi.fn(async () => { throw new Error('driver unavailable'); });
    const api = apiFor({ putLora });
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Vendor' }), 'ttn');
    await user.type(screen.getByRole('textbox', { name: 'CUPS address' }), 'https://cups.example.com');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Switch driver' }));
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('partially saved');
    expect(alert).toHaveTextContent('driver unavailable');
    expect(api.putStation).toHaveBeenCalledOnce();
    expect(api.putBridge).toHaveBeenCalledWith({ enabled: false });
    expect(screen.getByRole('button', { name: 'Save and apply' })).toBeEnabled();
  });

  it('keeps the saved MQTT target snapshot when the final driver switch fails', async () => {
    const putLora = vi.fn(async () => { throw new Error('driver restart rejected'); });
    const putBridge = vi.fn(async () => ({ applied: true }));
    const api = apiFor({
      getLora: vi.fn(async (): Promise<LoraConfig> => ({ ...LORA, uplink_driver: 'station' })),
      getBridge: vi.fn(async () => ({ ...BRIDGE, enabled: false, password_set: false })),
      putBridge,
      putLora,
    });
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Vendor' }), 'thinklink');
    const broker = screen.getByRole('textbox', { name: 'Broker address' });
    await user.clear(broker);
    await user.type(broker, 'mqtt://saved-target.example.com:1883');
    await user.type(screen.getByLabelText('Password'), 'new-secret');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Switch driver' }));

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent(catalogs.en['lns.partialSaved']);
    expect(alert).toHaveTextContent('driver restart rejected');
    expect(alert).not.toHaveTextContent(catalogs.en['lns.saved']);
    expect(putBridge).toHaveBeenCalledOnce();
    expect(putBridge).toHaveBeenCalledWith(expect.objectContaining({
      enabled: true,
      broker_uri: 'mqtt://saved-target.example.com:1883',
      password: 'new-secret',
    }));
    expect(putLora).toHaveBeenCalledWith({ uplink_driver: 'pktfwd' });
    expect(screen.getByLabelText('Password')).toHaveValue('');
    expect(screen.getByText(catalogs.en['lns.passwordKeep'])).toBeInTheDocument();
  });

  it('performs zero activation writes when the inactive BasicStation target save fails', async () => {
    const putStation = vi.fn(async () => { throw new Error('target rejected'); });
    const api = apiFor({ putStation });
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Vendor' }), 'ttn');
    await user.type(screen.getByRole('textbox', { name: 'CUPS address' }), 'https://cups.example.com');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Switch driver' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('target rejected');
    expect(putStation).toHaveBeenCalledOnce();
    expect(api.putBridge).not.toHaveBeenCalled();
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('does not switch the driver when BasicStation target saves but bridge deactivation fails', async () => {
    const putBridge = vi.fn(async () => { throw new Error('bridge deactivation failed'); });
    const api = apiFor({ putBridge });
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Vendor' }), 'ttn');
    await user.type(screen.getByRole('textbox', { name: 'CUPS address' }), 'https://cups.example.com');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Switch driver' }));
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('partially saved');
    expect(alert).toHaveTextContent('bridge deactivation failed');
    expect(api.putStation).toHaveBeenCalledOnce();
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('validates the complete target before asking for activation confirmation', async () => {
    const api = apiFor();
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Vendor' }), 'ttn');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(await screen.findByText('This field is required')).toHaveAttribute('role', 'alert');
    expect(api.putStation).not.toHaveBeenCalled();
    expect(api.putBridge).not.toHaveBeenCalled();
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('cancels a driver change without mutating any backend configuration', async () => {
    const api = apiFor();
    const user = userEvent.setup();
    renderPage(api);
    await user.selectOptions(await screen.findByRole('combobox', { name: 'Vendor' }), 'ttn');
    await user.type(screen.getByRole('textbox', { name: 'CUPS address' }), 'https://cups.example.com');
    await user.click(screen.getByRole('button', { name: 'Save and apply' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Cancel' }));
    expect(api.putLora).not.toHaveBeenCalled();
    expect(api.putBridge).not.toHaveBeenCalled();
    expect(api.putStation).not.toHaveBeenCalled();
  });

  it('exposes bridge status failure and retries to an empty state', async () => {
    const bridgeStatus = vi.fn()
      .mockRejectedValueOnce(new Error('broker status unavailable'))
      .mockResolvedValue({ ...BRIDGE_STATUS, enabled: false });
    const user = userEvent.setup();
    renderPage(apiFor({ bridgeStatus }));
    expect(await screen.findByRole('alert')).toHaveTextContent('broker status unavailable');
    await user.click(screen.getByRole('button', { name: 'Retry' }));
    expect(await screen.findByText('MQTT bridge is disabled')).toBeInTheDocument();
    expect(bridgeStatus).toHaveBeenCalledTimes(2);
  });

  it('polls bridge status every five seconds and aborts/cleans up on unmount', async () => {
    vi.useFakeTimers();
    const signals: AbortSignal[] = [];
    const bridgeStatus = vi.fn((signal?: AbortSignal) => { if (signal) signals.push(signal); return Promise.resolve(BRIDGE_STATUS); });
    const view = renderPage(apiFor({ bridgeStatus }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(bridgeStatus).toHaveBeenCalledTimes(1);
    await act(async () => vi.advanceTimersByTimeAsync(5_000));
    expect(bridgeStatus).toHaveBeenCalledTimes(2);
    expect(signals[0]?.aborted).toBe(true);
    view.unmount();
    expect(signals[1]?.aborted).toBe(true);
    await act(async () => vi.advanceTimersByTimeAsync(10_000));
    expect(bridgeStatus).toHaveBeenCalledTimes(2);
  });

  it('classifies a bridge status deadline as an accessible timeout with retry', async () => {
    vi.useFakeTimers();
    let statusSignal: AbortSignal | undefined;
    const bridgeStatus = vi.fn((signal?: AbortSignal) => {
      statusSignal = signal;
      return new Promise<BridgeStatus>((_, reject) => {
        signal?.addEventListener('abort', () => reject(new DOMException('Aborted', 'AbortError')), { once: true });
      });
    });
    renderPage(apiFor({ bridgeStatus }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(bridgeStatus).toHaveBeenCalledOnce();
    await act(async () => vi.advanceTimersByTimeAsync(4_000));
    expect(statusSignal?.aborted).toBe(true);
    expect(screen.getByRole('heading', { name: 'Request timed out' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Retry' })).toBeInTheDocument();
  });

  it('uses typed Japanese and Spanish labels instead of English fallbacks', async () => {
    const jaView = renderPage(apiFor(), 'ja');
    expect(await screen.findByLabelText('クライアント ID')).toBeInTheDocument();
    expect(screen.getByRole('checkbox', { name: 'クリーンセッション' })).toBeInTheDocument();
    jaView.unmount();

    renderPage(apiFor(), 'es');
    expect(await screen.findByLabelText('ID de cliente')).toBeInTheDocument();
    expect(screen.getByRole('checkbox', { name: 'Sesión limpia' })).toBeInTheDocument();
    expect(catalogs.ja['lns.saveFailed']).not.toBe(catalogs.en['lns.saveFailed']);
    expect(catalogs.es['lns.deleteCertificateMessage']).not.toBe(catalogs.en['lns.deleteCertificateMessage']);
  });
});
