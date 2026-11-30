import type { Page, Request } from '@playwright/test';

export interface ApiCall { method: string; path: string; body: unknown }
export interface ApiFixtureOptions { firmwareUploadOk?: boolean }
export interface ApiFixtureState { calls: ApiCall[]; firmwareUploadOk: boolean; unhandled: string[] }

export const API_ROUTE_CONTRACT = [
  ['POST', '/api/login'], ['POST', '/api/logout'], ['GET', '/api/auth/state'], ['PUT', '/api/password'],
  ['GET', '/api/status'], ['GET', '/api/device/info'], ['GET', '/api/ethernet'], ['PUT', '/api/ethernet'], ['POST', '/api/ethernet/power'],
  ['GET', '/api/ntp'], ['PUT', '/api/ntp'],
  ['GET', '/api/wifi'], ['PUT', '/api/wifi'], ['GET', '/api/wifi/scan'], ['GET', '/api/lora'], ['PUT', '/api/lora'],
  ['GET', '/api/station'], ['PUT', '/api/station'], ['GET', '/api/cellular'], ['PUT', '/api/cellular'], ['GET', '/api/cellular/status'],
  ['GET', '/api/wireguard'], ['PUT', '/api/wireguard'], ['GET', '/api/wireguard/status'], ['POST', '/api/wireguard/keygen'],
  ['GET', '/api/mqtt_bridge'], ['PUT', '/api/mqtt_bridge'], ['GET', '/api/mqtt_bridge/status'],
  ['POST', '/api/mqtt_bridge/cert?kind=ca'], ['DELETE', '/api/mqtt_bridge/cert?kind=ca'],
  ['GET', '/api/remote_config'], ['PUT', '/api/remote_config'], ['GET', '/api/remote_config/status'],
  ['POST', '/api/remote_config/cert?kind=ca'], ['DELETE', '/api/remote_config/cert?kind=ca'],
  ['POST', '/api/restart'], ['GET', '/api/logs?after=0&max=200'], ['DELETE', '/api/logs'], ['GET', '/api/logs/download'],
  ['GET', '/api/fs'], ['POST', '/api/fs/upload?path=web%2Findex.html'], ['GET', '/api/firmware'], ['POST', '/api/firmware/upload'],
] as const;

function bodyOf(request: Request): unknown {
  try { return request.postDataJSON(); } catch { return request.postData(); }
}

function applyCellularUpdate(
  config: {
    enabled: boolean;
    apn: string;
    username: string;
    password_set: boolean;
    pin_set: boolean;
    priority: 'primary' | 'backup';
  },
  body: Record<string, unknown> | null,
): void {
  if (!body) return;
  if (typeof body.enabled === 'boolean') config.enabled = body.enabled;
  if (typeof body.apn === 'string') config.apn = body.apn;
  if (typeof body.username === 'string') config.username = body.username;
  if (typeof body.password === 'string' && body.password.length > 0) config.password_set = true;
  if (typeof body.pin === 'string' && body.pin.length > 0) config.pin_set = true;
  if (body.priority === 'primary' || body.priority === 'backup') config.priority = body.priority;
}

export async function installApiFixture(page: Page, options: ApiFixtureOptions = {}): Promise<ApiFixtureState> {
  const state: ApiFixtureState = { calls: [], firmwareUploadOk: options.firmwareUploadOk !== false, unhandled: [] };
  const db = {
    lora: {
      gateway_id: '5a53012a00000288', server_address: 'thinklink.manthink.cn', region: 'AS923-2',
      serv_port_up: 1770, serv_port_down: 1770, keepalive_interval: 10, stat_interval: 30, push_timeout_ms: 100,
      beacon_period: 0, beacon_freq_hz: 923400000, beacon_datarate: 9, beacon_bw_hz: 125000, beacon_power: 14, beacon_infodesc: 0,
      chan_Lora_std: { enable: true, radio: 1, if: -200000, bandwidth: 250000, spread_factor: 7 },
      chan_freqs: [921400000, 921600000, 921800000, 922000000, 922200000, 922400000, 922600000, 922800000],
      chan_radios: [0, 0, 0, 0, 1, 1, 1, 1], uplink_driver: 'pktfwd',
    },
    ethernet: { is_dhcp: true, static_ip: '192.168.1.50', static_netmask: '255.255.255.0', static_gateway: '192.168.1.1', static_dns_main: '223.5.5.5', static_dns_backup: '114.114.114.114', power_on: true },
    ntp: { servers: ['ntp.aliyun.com', 'cn.pool.ntp.org', 'pool.ntp.org'], timezone: 'CST-8' },
    wifi: { enabled: true, ssid: 'GD6-5A53012A00000288', channel: 1, max_connections: 4, password_set: true, sta: { enabled: false, ssid: '', password_set: false } },
    cellular: { enabled: true, apn: 'cmnet', username: '', password_set: false, pin_set: false, priority: 'backup' },
    wireguard: {
      enabled: false, private_key_set: false, public_key: '', address: '', listen_port: 0, mtu: 1420,
      peer: { public_key: '', preshared_key_set: false, endpoint: '', port: 51820, allowed_ips: ['10.8.0.0/24'], persistent_keepalive: 25 },
    },
    bridge: { enabled: true, broker_uri: 'mqtt://thinklink.manthink.cn:1883', client_id: '', username: 'mzwl', password_set: true, qos_up: 0, qos_dn: 0, keepalive: 60, clean_session: true, tls: { use_bundle: true, client_auth: false, ca_present: false, cert_present: false, key_present: false }, local_port_up: 1700, local_port_dn: 1701 },
    station: { effective_mode: 'direct', tc: { uri: '', trust_set: false, crt_set: false, key_set: false, auth: 'none' }, cups: { uri: '', trust_set: false, crt_set: false, key_set: false, auth: 'none' } },
    remote: { enabled: false, broker_uri: '', client_id: '', username: '', password_set: false, qos: 1, keepalive: 60, clean_session: true, topic_req: '', topic_resp: '', tls: { use_bundle: true, client_auth: false, ca_present: false, cert_present: false, key_present: false } },
  };
  const clone = <T>(value: T): T => JSON.parse(JSON.stringify(value)) as T;

  await page.route('**/api/**', async (route) => {
    const request = route.request();
    const url = new URL(request.url());
    if (!url.pathname.startsWith('/api/')) return route.continue();
    const method = request.method();
    const key = `${method} ${url.pathname}`;
    const body = bodyOf(request) as Record<string, unknown> | null;
    state.calls.push({ method, path: `${url.pathname}${url.search}`, body });
    const json = (value: unknown, status = 200) => route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(value) });

    if (key === 'POST /api/login') return json({ token: 'e2e-token', expires_in: 86400 });
    if (key === 'POST /api/logout') return json({ ok: true });
    if (key === 'GET /api/auth/state') return json({ using_default: true });
    if (key === 'PUT /api/password') return json({ ok: true });
    if (key === 'GET /api/status') return json({
      system: { uptime_seconds: 8460, free_heap: 4712960, total_heap: 8388608, chip_model: 'ESP32-S3', sdk_version: 'v5.5', firmware: '1.4.2', build_date: '2026-07-02', model: 'GDI618' },
      ethernet: { connected: true, link_up: true, power_on: true, mac: '5a:53:01:2a:02:88', ip: '192.168.1.210', netmask: '255.255.255.0', gateway: '192.168.1.254', dns_main: '223.5.5.5', dns_backup: '114.114.114.114', is_dhcp: true, speed: '100M', duplex: 'FULL' },
      wifi_ap: { started: true, ip: '192.168.4.1', ssid: 'GD6-5A53012A00000288', channel: 1, connected_stations: 1, sta_connected: false, sta_ssid: '', sta_ip: '', sta_rssi: 0 },
      lora: { driver: db.lora.uplink_driver, running: true, connected: true, server_address: db.lora.server_address, serv_port_up: db.lora.serv_port_up, serv_port_down: db.lora.serv_port_down, gateway_id: db.lora.gateway_id, region: db.lora.region },
      spiffs: { total_bytes: 2424832, used_bytes: 431104 },
    });
    if (key === 'GET /api/device/info') return json({
      model: 'GDI618',
      gateway_id: db.lora.gateway_id,
      mac: '5a:53:01:2a:02:88',
      firmware: '1.4.2',
      build_date: '2026-07-02',
      chip_model: 'ESP32-S3',
      region: db.lora.region,
      driver: db.lora.uplink_driver,
      uptime_seconds: 8460,
      sdk_version: 'v5.5',
    });
    if (key === 'GET /api/ethernet') return json(clone(db.ethernet));
    if (key === 'PUT /api/ethernet') {
      Object.assign(db.ethernet, body);
      return json({ applied: true, power_on: db.ethernet.power_on, note: 'reboot required' });
    }
    if (key === 'POST /api/ethernet/power') {
      if (body?.action === 'on') db.ethernet.power_on = true;
      if (body?.action === 'off') db.ethernet.power_on = false;
      return json({ power_on: body?.action === 'cycle' ? true : db.ethernet.power_on });
    }
    if (key === 'GET /api/ntp') return json(clone(db.ntp));
    if (key === 'PUT /api/ntp') {
      if (typeof body.timezone === 'string') db.ntp.timezone = body.timezone;
      if (Array.isArray(body?.servers)) {
        db.ntp.servers = body.servers.filter((item): item is string => typeof item === 'string');
      }
      return json({ applied: true });
    }
    if (key === 'GET /api/wifi') return json(clone(db.wifi));
    if (key === 'PUT /api/wifi') { Object.assign(db.wifi, body); return json({ applied: true }); }
    if (key === 'GET /api/wifi/scan') return json({ networks: [
      { ssid: 'MANTHINK-5G', rssi: -46, channel: 6, authmode: 'wpa2' },
      { ssid: 'FreeWiFi', rssi: -83, channel: 1, authmode: 'open' },
    ] });
    if (key === 'GET /api/lora') return json(clone(db.lora));
    if (key === 'PUT /api/lora') { Object.assign(db.lora, body); return json({ applied: true, restart_scheduled: true }); }
    if (key === 'GET /api/station') return json(clone(db.station));
    if (key === 'PUT /api/station') return json({ applied: true, effective_mode: 'direct', note: 'saved' });
    if (key === 'GET /api/cellular') return json(clone(db.cellular));
    if (key === 'PUT /api/cellular') { applyCellularUpdate(db.cellular, body); return json({ applied: true }); }
    if (key === 'GET /api/cellular/status') return json({ modem_present: true, sim_state: 'ready', reg_state: 'home', rssi_dbm: -71, csq_raw: 21, signal_bars: 4, ber: 0, operator: 'CHINA MOBILE', access_tech: 'LTE', imei: '867435051234567', iccid: '89860622180012345678', apn_active: 'cmnet', ppp_connected: true, ip: '10.132.44.19', netmask: '255.255.255.255', gateway: '10.64.64.64' });
    if (key === 'GET /api/wireguard') return json(clone(db.wireguard));
    if (key === 'PUT /api/wireguard') {
      if (body && typeof body.enabled === 'boolean') db.wireguard.enabled = body.enabled;
      if (body && typeof body.address === 'string') db.wireguard.address = body.address;
      if (body && typeof body.private_key === 'string' && body.private_key) {
        db.wireguard.private_key_set = true;
        db.wireguard.public_key = 'uP3x2X4Y5Z6a7b8c9d0e1f2g3h4i5j6k7l8m9n0o1pA=';
      }
      const peer = body?.peer as Record<string, unknown> | undefined;
      if (peer) {
        if (typeof peer.public_key === 'string') db.wireguard.peer.public_key = peer.public_key;
        if (typeof peer.endpoint === 'string') db.wireguard.peer.endpoint = peer.endpoint;
        if (typeof peer.port === 'number') db.wireguard.peer.port = peer.port;
        if (Array.isArray(peer.allowed_ips)) db.wireguard.peer.allowed_ips = peer.allowed_ips as string[];
        if (typeof peer.preshared_key === 'string' && peer.preshared_key) db.wireguard.peer.preshared_key_set = true;
        if (peer.clear_preshared_key === true) db.wireguard.peer.preshared_key_set = false;
      }
      return json({ applied: true, public_key: db.wireguard.public_key });
    }
    if (key === 'GET /api/wireguard/status') return json({
      enabled: db.wireguard.enabled,
      state: db.wireguard.enabled ? 'connected' : 'disabled',
      peer_up: db.wireguard.enabled,
      time_synced: true,
      interface_ip: db.wireguard.address,
      public_key: db.wireguard.public_key,
      endpoint: db.wireguard.peer.endpoint ? `${db.wireguard.peer.endpoint}:${db.wireguard.peer.port}` : '',
      endpoint_ip: db.wireguard.enabled ? '203.0.113.10' : '',
      uplink: 'eth',
      routing_mode: db.wireguard.peer.allowed_ips.includes('0.0.0.0/0') ? 'full' : 'split',
      last_handshake_epoch: db.wireguard.enabled ? 1764204900 : 0,
      last_handshake_age_s: db.wireguard.enabled ? 12 : -1,
      uptime_s: db.wireguard.enabled ? 420 : 0,
      tx_bytes: db.wireguard.enabled ? 12480 : 0,
      rx_bytes: db.wireguard.enabled ? 9216 : 0,
      tx_packets: db.wireguard.enabled ? 42 : 0,
      rx_packets: db.wireguard.enabled ? 38 : 0,
      handshake_count: db.wireguard.enabled ? 2 : 0,
      last_error: '',
    });
    if (key === 'POST /api/wireguard/keygen') return json({
      private_key: 'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=',
      public_key: 'uP3x2X4Y5Z6a7b8c9d0e1f2g3h4i5j6k7l8m9n0o1pA=',
    });
    if (key === 'GET /api/mqtt_bridge') return json(clone(db.bridge));
    if (key === 'PUT /api/mqtt_bridge') return json({ applied: true, pkt_fwd_restart: true });
    if (key === 'GET /api/mqtt_bridge/status') return json({ enabled: true, broker_connected: true, broker_uri: db.bridge.broker_uri, last_disconnect_reason: '', uptime_s: 3841, rx_uplink_count: 1204, tx_publish_count: 1204, publish_error_count: 0, rx_subscribe_count: 37, tx_pullresp_count: 37, last_uplink_ms: 8452000, last_downlink_ms: 8390000 });
    if (key === 'GET /api/remote_config') return json(clone(db.remote));
    if (key === 'PUT /api/remote_config') return json({ applied: true });
    if (key === 'GET /api/remote_config/status') return json({ enabled: false, broker_connected: false, broker_uri: '', last_disconnect_reason: '', uptime_s: 0, rx_request_count: 0, tx_response_count: 0, auth_fail_count: 0, last_request_ms: 0, last_op: '' });
    if (/^\/api\/(?:mqtt_bridge|remote_config)\/cert$/.test(url.pathname)) return json(method === 'DELETE' ? { deleted: true } : { uploaded: true });
    if (key === 'POST /api/restart') return json(body?.type === 'system' ? { restarting: true } : { restarted: true });
    if (key === 'GET /api/logs') return json({ entries: [{ seq: 1, ts_ms: 8452000, local_time: '2026-11-18 14:21:24.123 +0800', level: 'INFO', tag: 'pkt_fwd', msg: 'JSON up: rxpk' }], last_seq: 1 });
    if (key === 'DELETE /api/logs') return json({ ok: true });
    if (key === 'GET /api/logs/download') return route.fulfill({ status: 200, contentType: 'text/plain', body: 'fixture logs\n' });
    if (key === 'GET /api/fs') return json({ total: 2424832, used: 431104, free: 1993728, files: [{ path: 'web/index.html', size: 118234 }, { path: 'global_conf.json', size: 4210 }] });
    if (key === 'POST /api/fs/upload') return json({ ok: true, path: url.searchParams.get('path') ?? '', size: request.postDataBuffer()?.byteLength ?? 0 });
    if (key === 'GET /api/firmware') return json({ version: '1.4.2', build_date: '2026-07-02', idf_version: 'v5.5', running_partition: 'ota_0', next_partition: 'ota_1', app_size: 2883584 });
    if (key === 'POST /api/firmware/upload') return json(state.firmwareUploadOk ? { ok: true, version: '1.4.3' } : { ok: false });
    state.unhandled.push(key);
    return json({ error: `fixture missing: ${key}` }, 501);
  });
  return state;
}
