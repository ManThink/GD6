import type { ApiClient } from './client';
import type {
  ApplyResult,
  AuthState,
  BridgeConfig,
  BridgeStatus,
  BridgeUpdate,
  CellularConfig,
  CellularStatus,
  CellularUpdate,
  CertKind,
  DeviceInfo,
  EthernetConfig,
  EthernetUpdate,
  NtpConfig,
  NtpUpdate,
  FileSystemState,
  FirmwareInfo,
  GatewayStatus,
  LoginResponse,
  LogResponse,
  LoraConfig,
  LoraUpdate,
  RemoteConfig,
  RemoteStatus,
  RemoteUpdate,
  RestartType,
  StationConfig,
  StationEndpointUpdate,
  StationUpdate,
  UploadResult,
  WifiConfig,
  WifiScanResponse,
  WifiStationUpdate,
  WifiUpdate,
  WireGuardApplyResult,
  WireGuardConfig,
  WireGuardKeypair,
  WireGuardStatus,
  WireGuardUpdate,
} from './types';

export interface GatewayApi {
  token(): string;
  setToken(token: string | null): void;
  onUnauthorized(listener: () => void): () => void;
  login(password: string): Promise<LoginResponse>;
  logout(): Promise<{ ok: boolean }>;
  authState(): Promise<AuthState>;
  setPassword(currentPassword: string, newPassword: string): Promise<{ ok: boolean }>;
  status(signal?: AbortSignal): Promise<GatewayStatus>;
  deviceInfo(signal?: AbortSignal): Promise<DeviceInfo>;
  getEthernet(signal?: AbortSignal): Promise<EthernetConfig>;
  putEthernet(body: EthernetUpdate): Promise<ApplyResult>;
  getNtp(signal?: AbortSignal): Promise<NtpConfig>;
  putNtp(body: NtpUpdate): Promise<ApplyResult>;
  ethernetPower(action: 'on' | 'off' | 'cycle'): Promise<{ power_on: boolean }>;
  getWifi(signal?: AbortSignal): Promise<WifiConfig>;
  putWifi(body: WifiUpdate): Promise<ApplyResult>;
  wifiScan(signal?: AbortSignal): Promise<WifiScanResponse>;
  getLora(signal?: AbortSignal): Promise<LoraConfig>;
  putLora(body: LoraUpdate): Promise<ApplyResult>;
  getStation(signal?: AbortSignal): Promise<StationConfig>;
  putStation(body: StationUpdate): Promise<ApplyResult>;
  getCellular(signal?: AbortSignal): Promise<CellularConfig>;
  putCellular(body: CellularUpdate): Promise<ApplyResult>;
  cellularStatus(signal?: AbortSignal): Promise<CellularStatus>;
  getWireGuard(signal?: AbortSignal): Promise<WireGuardConfig>;
  putWireGuard(body: WireGuardUpdate): Promise<WireGuardApplyResult>;
  wireguardStatus(signal?: AbortSignal): Promise<WireGuardStatus>;
  wireguardKeygen(): Promise<WireGuardKeypair>;
  getBridge(signal?: AbortSignal): Promise<BridgeConfig>;
  putBridge(body: BridgeUpdate): Promise<ApplyResult>;
  bridgeStatus(signal?: AbortSignal): Promise<BridgeStatus>;
  bridgeCertPut(kind: CertKind, data: ArrayBuffer): Promise<{ uploaded: boolean }>;
  bridgeCertDelete(kind: CertKind): Promise<{ deleted: boolean }>;
  getRemote(signal?: AbortSignal): Promise<RemoteConfig>;
  putRemote(body: RemoteUpdate): Promise<ApplyResult>;
  remoteStatus(signal?: AbortSignal): Promise<RemoteStatus>;
  remoteCertPut(kind: CertKind, data: ArrayBuffer): Promise<{ uploaded: boolean }>;
  remoteCertDelete(kind: CertKind): Promise<{ deleted: boolean }>;
  restart(type: RestartType): Promise<{ restarting?: boolean; restarted?: boolean }>;
  logs(after: number, max: number, signal?: AbortSignal): Promise<LogResponse>;
  logsClear(): Promise<{ ok: boolean }>;
  logsDownload(): Promise<Blob>;
  fsList(signal?: AbortSignal): Promise<FileSystemState>;
  fsUpload(path: string, data: ArrayBuffer, onProgress: (fraction: number) => void, signal?: AbortSignal): Promise<UploadResult>;
  firmware(signal?: AbortSignal): Promise<FirmwareInfo>;
  firmwareUpload(data: ArrayBuffer, onProgress: (fraction: number) => void, signal?: AbortSignal): Promise<UploadResult>;
}

function omitBlank<T extends object>(body: T, keys: readonly (keyof T)[]): T {
  const clean = { ...body };
  for (const key of keys) {
    if (clean[key] === '') delete clean[key];
  }
  return clean;
}

function cleanWifi(body: WifiUpdate): WifiUpdate {
  const clean = omitBlank(body, ['password']);
  if (clean.sta) clean.sta = omitBlank<WifiStationUpdate>(clean.sta, ['password']);
  return clean;
}

function cleanStationEndpoint(endpoint: StationEndpointUpdate | undefined): StationEndpointUpdate | undefined {
  return endpoint ? omitBlank(endpoint, ['trust', 'crt', 'key']) : undefined;
}

function cleanStation(body: StationUpdate): StationUpdate {
  const clean = { ...body };
  if (clean.tc) clean.tc = cleanStationEndpoint(clean.tc);
  if (clean.cups) clean.cups = cleanStationEndpoint(clean.cups);
  return clean;
}

function cleanWireGuard(body: WireGuardUpdate): WireGuardUpdate {
  const clean = omitBlank(body, ['private_key']);
  if (clean.peer) {
    clean.peer = omitBlank(clean.peer, ['preshared_key']);
  }
  return clean;
}

export function createGatewayApi(client: ApiClient): GatewayApi {
  const certPut = (base: string, kind: CertKind, data: ArrayBuffer) =>
    client.request<{ uploaded: boolean }>({ method: 'POST', path: `${base}?kind=${kind}`, body: data });
  const certDelete = (base: string, kind: CertKind) =>
    client.request<{ deleted: boolean }>({ method: 'DELETE', path: `${base}?kind=${kind}` });

  return {
    token: () => client.token(),
    setToken: (token) => client.setToken(token),
    onUnauthorized: (listener) => client.onUnauthorized(listener),
    login: (password) => client.request({ method: 'POST', path: '/api/login', json: { password } }),
    logout: () => client.request({ method: 'POST', path: '/api/logout' }),
    authState: () => client.request({ method: 'GET', path: '/api/auth/state' }),
    setPassword: (currentPassword, newPassword) =>
      client.request({
        method: 'PUT',
        path: '/api/password',
        json: { current_password: currentPassword, new_password: newPassword },
      }),
    status: (signal) => client.request({ method: 'GET', path: '/api/status', signal }),
    deviceInfo: (signal) => client.request({ method: 'GET', path: '/api/device/info', signal }),
    getEthernet: (signal) => client.request({ method: 'GET', path: '/api/ethernet', signal }),
    putEthernet: (body) => client.request({ method: 'PUT', path: '/api/ethernet', json: body }),
    getNtp: (signal) => client.request({ method: 'GET', path: '/api/ntp', signal }),
    putNtp: (body) => client.request({ method: 'PUT', path: '/api/ntp', json: body }),
    ethernetPower: (action) =>
      client.request({ method: 'POST', path: '/api/ethernet/power', json: { action } }),
    getWifi: (signal) => client.request({ method: 'GET', path: '/api/wifi', signal }),
    putWifi: (body) => client.request({ method: 'PUT', path: '/api/wifi', json: cleanWifi(body) }),
    wifiScan: (signal) => client.request({ method: 'GET', path: '/api/wifi/scan', signal }),
    getLora: (signal) => client.request({ method: 'GET', path: '/api/lora', signal }),
    putLora: (body) => client.request({ method: 'PUT', path: '/api/lora', json: body }),
    getStation: (signal) => client.request({ method: 'GET', path: '/api/station', signal }),
    putStation: (body) => client.request({ method: 'PUT', path: '/api/station', json: cleanStation(body) }),
    getCellular: (signal) => client.request({ method: 'GET', path: '/api/cellular', signal }),
    putCellular: (body) =>
      client.request({ method: 'PUT', path: '/api/cellular', json: omitBlank(body, ['password', 'pin']) }),
    cellularStatus: (signal) => client.request({ method: 'GET', path: '/api/cellular/status', signal }),
    getWireGuard: (signal) => client.request({ method: 'GET', path: '/api/wireguard', signal }),
    putWireGuard: (body) =>
      client.request({ method: 'PUT', path: '/api/wireguard', json: cleanWireGuard(body) }),
    wireguardStatus: (signal) => client.request({ method: 'GET', path: '/api/wireguard/status', signal }),
    wireguardKeygen: () => client.request({ method: 'POST', path: '/api/wireguard/keygen' }),
    getBridge: (signal) => client.request({ method: 'GET', path: '/api/mqtt_bridge', signal }),
    putBridge: (body) =>
      client.request({ method: 'PUT', path: '/api/mqtt_bridge', json: omitBlank(body, ['password']) }),
    bridgeStatus: (signal) => client.request({ method: 'GET', path: '/api/mqtt_bridge/status', signal }),
    bridgeCertPut: (kind, data) => certPut('/api/mqtt_bridge/cert', kind, data),
    bridgeCertDelete: (kind) => certDelete('/api/mqtt_bridge/cert', kind),
    getRemote: (signal) => client.request({ method: 'GET', path: '/api/remote_config', signal }),
    putRemote: (body) =>
      client.request({ method: 'PUT', path: '/api/remote_config', json: omitBlank(body, ['password']) }),
    remoteStatus: (signal) => client.request({ method: 'GET', path: '/api/remote_config/status', signal }),
    remoteCertPut: (kind, data) => certPut('/api/remote_config/cert', kind, data),
    remoteCertDelete: (kind) => certDelete('/api/remote_config/cert', kind),
    restart: (type) => client.request({ method: 'POST', path: '/api/restart', json: { type } }),
    logs: (after, max, signal) =>
      client.request({ method: 'GET', path: `/api/logs?after=${after}&max=${max}`, signal }),
    logsClear: () => client.request({ method: 'DELETE', path: '/api/logs' }),
    logsDownload: () =>
      client.request({ method: 'GET', path: '/api/logs/download', responseType: 'blob' }),
    fsList: (signal) => client.request({ method: 'GET', path: '/api/fs', signal }),
    fsUpload: (path, data, onProgress, signal) =>
      client.upload({ path: `/api/fs/upload?path=${encodeURIComponent(path)}`, data, onProgress, signal }),
    firmware: (signal) => client.request({ method: 'GET', path: '/api/firmware', signal }),
    firmwareUpload: (data, onProgress, signal) =>
      client.upload({ path: '/api/firmware/upload', data, onProgress, signal }),
  };
}
