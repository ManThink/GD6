import { cleanup, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { WireGuardConfig, WireGuardStatus } from '../../api/types';
import { createGatewayApiStub, WIREGUARD_STATUS_FIXTURE } from '../../app/task4-test-fixtures';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import { parseWireGuardConf } from './confParser';
import { validateWireGuardForm } from './validation';
import { WireGuardPage } from './WireGuardPage';

const VALID_PRIV = 'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAE=';
const VALID_PUB = 'uP3x2X4Y5Z6a7b8c9d0e1f2g3h4i5j6k7l8m9n0o1pA=';
const VALID_PEER_PUB = 'BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBA=';
const VALID_PSK = 'CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCA=';

const DEFAULT_CFG: WireGuardConfig = {
  enabled: false,
  private_key_set: false,
  public_key: '',
  address: '',
  listen_port: 0,
  mtu: 1420,
  peer: {
    public_key: '',
    preshared_key_set: false,
    endpoint: '',
    port: 51820,
    allowed_ips: ['10.8.0.0/24'],
    persistent_keepalive: 25,
  },
};

function Providers({ api, children }: { api: GatewayApi; children: ReactNode }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage="zh">
        <ToastProvider>{children}</ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

describe('WireGuard .conf parser', () => {
  it('parses standard client config with comments and skips IPv6 entries with warning', () => {
    const raw = `
# Generated client config
[Interface]
PrivateKey = ${VALID_PRIV}
Address = 10.8.0.2/24, fd00::2/64
ListenPort = 51821
MTU = 1380

[Peer]
PublicKey = ${VALID_PEER_PUB}
PresharedKey = ${VALID_PSK}
Endpoint = vpn.example.com:51820 ; server endpoint
AllowedIPs = 10.8.0.0/24, 172.16.0.0/16, ::/0
PersistentKeepalive = 25

[Peer]
PublicKey = ${VALID_PUB}
`;
    const parsed = parseWireGuardConf(raw);
    expect(parsed.ok).toBe(true);
    expect(parsed.data?.privateKey).toBe(VALID_PRIV);
    expect(parsed.data?.address).toBe('10.8.0.2/24');
    expect(parsed.data?.listenPort).toBe('51821');
    expect(parsed.data?.mtu).toBe('1380');
    expect(parsed.data?.peerPublicKey).toBe(VALID_PEER_PUB);
    expect(parsed.data?.presharedKey).toBe(VALID_PSK);
    expect(parsed.data?.endpoint).toBe('vpn.example.com');
    expect(parsed.data?.port).toBe('51820');
    expect(parsed.data?.allowedIps).toEqual(['10.8.0.0/24', '172.16.0.0/16']);
    expect(parsed.data?.persistentKeepalive).toBe('25');
    expect(parsed.data?.warnings).toContain('wireguard.importIpv6Skipped');
    expect(parsed.data?.warnings).toContain('wireguard.importMultiPeerIgnored');
  });

  it('rejects empty or non-WireGuard text', () => {
    expect(parseWireGuardConf('').ok).toBe(false);
    expect(parseWireGuardConf('hello world').ok).toBe(false);
  });
});

describe('WireGuard form validation', () => {
  it('requires key, address, peer pubkey, endpoint, and allowed_ips when enabled', () => {
    const result = validateWireGuardForm({
      enabled: true,
      privateKey: '',
      privateKeySet: false,
      address: '',
      listenPort: '0',
      mtu: '1420',
      peerPublicKey: '',
      presharedKey: '',
      endpoint: '',
      port: '51820',
      allowedIpsText: '',
      persistentKeepalive: '25',
    });
    expect(result.errors.privateKey).toBe('validation.required');
    expect(result.errors.address).toBe('validation.required');
    expect(result.errors.peerPublicKey).toBe('validation.required');
    expect(result.errors.endpoint).toBe('validation.required');
    expect(result.errors.allowedIps).toBe('validation.required');
  });

  it('rejects out-of-range MTU and duplicate AllowedIPs', () => {
    const result = validateWireGuardForm({
      enabled: true,
      privateKey: '',
      privateKeySet: true,
      address: '10.8.0.2/24',
      listenPort: '0',
      mtu: '1500',
      peerPublicKey: VALID_PEER_PUB,
      presharedKey: '',
      endpoint: 'vpn.example.com',
      port: '51820',
      allowedIpsText: '10.8.0.0/24, 10.8.0.99/24',
      persistentKeepalive: '25',
    });
    expect(result.errors.mtu).toBe('wireguard.errMtu');
    expect(result.errors.allowedIps).toBe('wireguard.errDuplicateAllowedIps');
  });
});

describe('WireGuardPage', () => {
  afterEach(() => {
    cleanup();
    vi.restoreAllMocks();
  });

  it('generates keypair, imports .conf, toggles full-tunnel preset, and submits PUT /api/wireguard', async () => {
    const user = userEvent.setup();
    const putWireGuard = vi.fn(async () => ({ applied: true, public_key: VALID_PUB }));
    const wireguardKeygen = vi.fn(async () => ({ private_key: VALID_PRIV, public_key: VALID_PUB }));
    const connectedStatus: WireGuardStatus = {
      ...WIREGUARD_STATUS_FIXTURE,
      enabled: true,
      state: 'connected',
      peer_up: true,
      interface_ip: '10.8.0.2/24',
      endpoint: 'vpn.example.com:51820',
      endpoint_ip: '203.0.113.10',
      routing_mode: 'full',
      last_handshake_age_s: 15,
      uptime_s: 300,
      tx_bytes: 2048,
      rx_bytes: 4096,
      tx_packets: 10,
      rx_packets: 12,
      handshake_count: 3,
    };
    const api = createGatewayApiStub({
      getWireGuard: vi.fn(async () => DEFAULT_CFG),
      putWireGuard,
      wireguardKeygen,
      wireguardStatus: vi.fn(async () => connectedStatus),
    });

    render(
      <Providers api={api}>
        <WireGuardPage />
      </Providers>,
    );

    expect(await screen.findByRole('heading', { name: 'WireGuard VPN' })).toBeInTheDocument();
    expect(await screen.findByText('203.0.113.10')).toBeInTheDocument();

    // Generate keypair
    await user.click(screen.getByRole('button', { name: '生成密钥对' }));
    expect(wireguardKeygen).toHaveBeenCalledTimes(1);
    expect(screen.getByLabelText(/本机公钥/)).toHaveValue(VALID_PUB);

    // Fill peer details & switch to full tunnel preset
    await user.click(screen.getByRole('checkbox', { name: '启用 WireGuard 隧道' }));
    await user.type(screen.getByLabelText(/隧道 IPv4 地址/), '10.8.0.2/24');
    await user.type(screen.getByLabelText(/对端公钥/), VALID_PEER_PUB);
    await user.type(screen.getByLabelText(/服务端地址/), 'vpn.example.com');
    await user.click(screen.getByRole('button', { name: '全局隧道 (0.0.0.0/0)' }));
    expect(screen.getByText(/已选择全局隧道/)).toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    expect(putWireGuard).toHaveBeenCalledWith({
      enabled: true,
      private_key: VALID_PRIV,
      address: '10.8.0.2/24',
      listen_port: 0,
      mtu: 1420,
      peer: {
        public_key: VALID_PEER_PUB,
        endpoint: 'vpn.example.com',
        port: 51820,
        allowed_ips: ['0.0.0.0/0'],
        persistent_keepalive: 25,
      },
    });
  });

  it('imports pasted .conf text into form fields', async () => {
    const user = userEvent.setup();
    const api = createGatewayApiStub({
      getWireGuard: vi.fn(async () => DEFAULT_CFG),
      wireguardStatus: vi.fn(async () => WIREGUARD_STATUS_FIXTURE),
    });

    render(
      <Providers api={api}>
        <WireGuardPage />
      </Providers>,
    );

    await screen.findByRole('heading', { name: 'WireGuard VPN' });
    await user.click(screen.getByRole('button', { name: '导入 .conf' }));
    const textarea = screen.getByLabelText(/粘贴 WireGuard 客户端配置/);
    await user.click(textarea);
    await user.paste(
      `[Interface]\nAddress = 10.9.0.5/24\n[Peer]\nPublicKey = ${VALID_PEER_PUB}\nEndpoint = 198.51.100.7:51820\nAllowedIPs = 10.9.0.0/24`,
    );
    await user.click(screen.getByRole('button', { name: '解析填入表单' }));
    expect(screen.getByLabelText(/隧道 IPv4 地址/)).toHaveValue('10.9.0.5/24');
    expect(screen.getByLabelText(/服务端地址/)).toHaveValue('198.51.100.7');
    expect(screen.getByLabelText(/允许网段/)).toHaveValue('10.9.0.0/24');
  });
});
