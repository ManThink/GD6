export type RestartType = 'lora' | 'system';
export type UplinkDriver = 'pktfwd' | 'station';
export type CertKind = 'ca' | 'cert' | 'key';
export type CellularPriority = 'primary' | 'backup';
export type StationCategory = 'tc' | 'cups';
export type StationAuth = 'none' | 'token' | 'server' | 'cert';

export interface TlsState {
  use_bundle: boolean;
  client_auth: boolean;
  ca_present: boolean;
  cert_present: boolean;
  key_present: boolean;
}

export interface ApplyResult {
  applied?: boolean;
  reboot_required?: boolean;
  restart_scheduled?: boolean;
  pkt_fwd_restart?: boolean;
  note?: string;
}

export interface LoginResponse {
  token: string;
  expires_in: number;
}

export interface AuthState {
  using_default: boolean;
}

export interface DeviceInfo {
  model: string;
  gateway_id: string;
  mac: string;
  firmware: string;
  build_date: string;
  chip_model: string;
  region: string;
  driver: UplinkDriver;
  uptime_seconds: number;
  sdk_version: string;
}

export interface SystemStatus {
  uptime_seconds: number;
  free_heap: number;
  total_heap: number;
  chip_model: string;
  sdk_version: string;
  firmware?: string;
  build_date?: string;
  model?: string;
}

export interface EthernetStatus {
  connected: boolean;
  link_up: boolean;
  power_on: boolean;
  mac: string;
  ip?: string;
  netmask?: string;
  gateway?: string;
  dns_main?: string;
  dns_backup?: string;
  is_dhcp?: boolean;
  speed?: string;
  duplex?: 'FULL' | 'HALF' | '-';
}

export interface WifiStatus {
  started: boolean;
  ip: string;
  ssid: string;
  channel: number;
  connected_stations: number;
  sta_connected: boolean;
  sta_ssid: string;
  sta_ip: string;
  sta_rssi: number;
}

export interface LoraStatus {
  driver: UplinkDriver;
  running: boolean;
  connected: boolean;
  server_address?: string;
  serv_port_up?: number;
  serv_port_down?: number;
  gateway_id?: string;
  region?: string;
}

export interface SpiffsStatus {
  total_bytes: number;
  used_bytes: number;
}

export interface GatewayStatus {
  system: SystemStatus;
  ethernet: EthernetStatus;
  wifi_ap: WifiStatus;
  lora: LoraStatus;
  spiffs: SpiffsStatus;
}

export interface EthernetConfig {
  is_dhcp: boolean;
  static_ip: string;
  static_netmask: string;
  static_gateway: string;
  static_dns_main: string;
  static_dns_backup: string;
  power_on: boolean;
}

export interface NtpConfig {
  servers: string[];
  timezone: string;
}

export interface NtpUpdate {
  servers: string[];
  timezone?: string;
}

export interface EthernetUpdate {
  is_dhcp?: boolean;
  static_ip?: string;
  static_netmask?: string;
  static_gateway?: string;
  static_dns_main?: string;
  static_dns_backup?: string;
  power_on?: boolean;
}

export interface WifiStationConfig {
  enabled: boolean;
  ssid: string;
  password_set: boolean;
}

export interface WifiConfig {
  enabled: boolean;
  ssid: string;
  channel: number;
  max_connections: number;
  password_set: boolean;
  sta: WifiStationConfig;
}

export interface WifiStationUpdate {
  enabled?: boolean;
  ssid?: string;
  password?: string;
}

export interface WifiUpdate {
  enabled?: boolean;
  password?: string;
  channel?: number;
  max_connections?: number;
  sta?: WifiStationUpdate;
}

export type WifiAuthMode =
  | 'open'
  | 'wep'
  | 'wpa'
  | 'wpa2'
  | 'wpa/wpa2'
  | 'wpa3'
  | 'wpa2/wpa3'
  | 'secured';

export interface WifiNetwork {
  ssid: string;
  rssi: number;
  channel: number;
  authmode: WifiAuthMode;
}

export interface WifiScanResponse {
  networks: WifiNetwork[];
}

export interface LoraStandardChannel {
  enable: boolean;
  radio: number;
  if: number;
  bandwidth: number;
  spread_factor: number;
}

export interface LoraConfig {
  gateway_id: string;
  server_address: string;
  region: string;
  serv_port_up: number;
  serv_port_down: number;
  keepalive_interval: number;
  stat_interval: number;
  push_timeout_ms: number;
  beacon_period: number;
  beacon_freq_hz: number;
  beacon_datarate: number;
  beacon_bw_hz: number;
  beacon_power: number;
  beacon_infodesc: number;
  chan_Lora_std: LoraStandardChannel;
  chan_freqs: number[];
  chan_radios: number[];
  uplink_driver: UplinkDriver;
}

export interface LoraStandardChannelUpdate {
  enable?: boolean;
  radio?: number;
  if?: number;
  bandwidth?: number;
  spread_factor?: number;
}

export interface LoraUpdate {
  server_address?: string;
  serv_port_up?: number;
  serv_port_down?: number;
  keepalive_interval?: number;
  stat_interval?: number;
  push_timeout_ms?: number;
  beacon_period?: number;
  beacon_freq_hz?: number;
  beacon_datarate?: number;
  beacon_bw_hz?: number;
  beacon_power?: number;
  beacon_infodesc?: number;
  chan_Lora_std?: LoraStandardChannelUpdate;
  chan_freqs?: number[];
  uplink_driver?: UplinkDriver;
  restart?: boolean;
}

export interface StationEndpointConfig {
  uri: string;
  trust_set: boolean;
  crt_set: boolean;
  key_set: boolean;
  auth: StationAuth;
}

export interface StationConfig {
  effective_mode: 'direct' | 'cups';
  tc: StationEndpointConfig;
  cups: StationEndpointConfig;
}

export interface StationEndpointUpdate {
  uri?: string;
  trust?: string;
  crt?: string;
  key?: string;
}

export interface StationUpdate {
  tc?: StationEndpointUpdate;
  cups?: StationEndpointUpdate;
}

export interface CellularConfig {
  enabled: boolean;
  apn: string;
  username: string;
  password_set: boolean;
  pin_set: boolean;
  priority: CellularPriority;
}

export interface CellularUpdate {
  enabled?: boolean;
  apn?: string;
  username?: string;
  password?: string;
  pin?: string;
  priority?: CellularPriority;
}

export type CellularSimState = 'absent' | 'pin_required' | 'ready' | 'error' | 'unknown';
export type CellularRegistrationState =
  | 'not_registered'
  | 'searching'
  | 'denied'
  | 'home'
  | 'roaming'
  | 'unknown';
export type CellularAccessTechnology = 'GSM' | 'UMTS' | 'LTE' | 'unknown';

export interface CellularStatus {
  modem_present: boolean;
  sim_state: CellularSimState;
  reg_state: CellularRegistrationState;
  rssi_dbm: number;
  csq_raw: number;
  signal_bars: number;
  ber: number;
  operator: string;
  access_tech: CellularAccessTechnology;
  imei: string;
  iccid: string;
  apn_active: string;
  ppp_connected: boolean;
  ip: string;
  netmask: string;
  gateway: string;
}

export interface TlsUpdate {
  use_bundle?: boolean;
  client_auth?: boolean;
}

export interface BridgeConfig {
  enabled: boolean;
  broker_uri: string;
  client_id: string;
  username: string;
  password_set: boolean;
  qos_up: 0 | 1;
  qos_dn: 0 | 1;
  keepalive: number;
  clean_session: boolean;
  tls: TlsState;
  local_port_up: number;
  local_port_dn: number;
}

export interface BridgeUpdate {
  enabled?: boolean;
  broker_uri?: string;
  client_id?: string;
  username?: string;
  password?: string;
  qos_up?: 0 | 1;
  qos_dn?: 0 | 1;
  keepalive?: number;
  clean_session?: boolean;
  tls?: TlsUpdate;
  local_port_up?: number;
  local_port_dn?: number;
}

export interface BridgeStatus {
  enabled: boolean;
  broker_connected: boolean;
  broker_uri: string;
  last_disconnect_reason: string;
  uptime_s: number;
  rx_uplink_count: number;
  tx_publish_count: number;
  publish_error_count: number;
  rx_subscribe_count: number;
  tx_pullresp_count: number;
  last_uplink_ms: number;
  last_downlink_ms: number;
}

export interface RemoteConfig {
  enabled: boolean;
  broker_uri: string;
  client_id: string;
  username: string;
  password_set: boolean;
  qos: 0 | 1;
  keepalive: number;
  clean_session: boolean;
  topic_req: string;
  topic_resp: string;
  tls: TlsState;
}

export interface RemoteUpdate {
  enabled?: boolean;
  broker_uri?: string;
  client_id?: string;
  username?: string;
  password?: string;
  qos?: 0 | 1;
  keepalive?: number;
  clean_session?: boolean;
  topic_req?: string;
  topic_resp?: string;
  tls?: TlsUpdate;
}

export interface RemoteStatus {
  enabled: boolean;
  broker_connected: boolean;
  broker_uri: string;
  last_disconnect_reason: string;
  uptime_s: number;
  rx_request_count: number;
  tx_response_count: number;
  auth_fail_count: number;
  last_request_ms: number;
  last_op: string;
}

export type LogLevel = 'DEBUG' | 'INFO' | 'WARN' | 'ERR';

export interface LogEntry {
  seq: number;
  ts_ms: number;
  local_time?: string;
  level: LogLevel;
  tag: string;
  msg: string;
}

export interface LogResponse {
  entries: LogEntry[];
  last_seq: number;
}

export interface FileEntry {
  path: string;
  size: number;
}

export interface FileSystemState {
  total: number;
  used: number;
  free: number;
  files: FileEntry[];
}

export interface FirmwareInfo {
  version: string;
  build_date: string;
  idf_version: string;
  running_partition: string;
  next_partition: string;
  app_size: number;
}

export interface UploadResult {
  ok: boolean;
  path?: string;
  size?: number;
  version?: string;
}

export interface WireGuardPeerConfig {
  public_key: string;
  preshared_key_set: boolean;
  endpoint: string;
  port: number;
  allowed_ips: string[];
  persistent_keepalive: number;
}

export interface WireGuardConfig {
  enabled: boolean;
  private_key_set: boolean;
  public_key: string;
  address: string;
  listen_port: number;
  mtu: number;
  peer: WireGuardPeerConfig;
}

export interface WireGuardPeerUpdate {
  public_key?: string;
  preshared_key?: string;
  clear_preshared_key?: boolean;
  endpoint?: string;
  port?: number;
  allowed_ips?: string[];
  persistent_keepalive?: number;
}

export interface WireGuardUpdate {
  enabled?: boolean;
  private_key?: string;
  address?: string;
  listen_port?: number;
  mtu?: number;
  peer?: WireGuardPeerUpdate;
}

export interface WireGuardApplyResult extends ApplyResult {
  public_key?: string;
}

export type WireGuardState =
  | 'disabled'
  | 'waiting_uplink'
  | 'waiting_time'
  | 'resolving'
  | 'connecting'
  | 'connected'
  | 'error'
  | 'unknown';

export interface WireGuardStatus {
  enabled: boolean;
  state: WireGuardState;
  peer_up: boolean;
  time_synced: boolean;
  interface_ip: string;
  public_key: string;
  endpoint: string;
  endpoint_ip: string;
  uplink: string;
  routing_mode: 'split' | 'full';
  last_handshake_epoch: number;
  last_handshake_age_s: number;
  uptime_s: number;
  tx_bytes: number;
  rx_bytes: number;
  tx_packets: number;
  rx_packets: number;
  handshake_count: number;
  last_error: string;
}

export interface WireGuardKeypair {
  private_key: string;
  public_key: string;
}
