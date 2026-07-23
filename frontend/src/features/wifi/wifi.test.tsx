import { act, cleanup, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { GatewayStatus, WifiConfig, WifiScanResponse, WifiUpdate } from '../../api/types';
import { AuthProvider } from '../../app/AuthProvider';
import { StatusProvider } from '../../app/StatusProvider';
import { createGatewayApiStub, STATUS_FIXTURE } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { catalogs, LANGUAGES, type Language } from '../../i18n/catalog';
import { I18nProvider } from '../../i18n/I18nProvider';
import { WifiPage } from './WifiPage';

const WIFI_CONFIG: WifiConfig = {
  enabled: true,
  ssid: 'LGW-Config',
  channel: 1,
  max_connections: 4,
  password_set: true,
  sta: { enabled: false, ssid: '', password_set: true },
};

function Providers({ api, children, language = 'zh' }: { api: GatewayApi; children: ReactNode; language?: Language }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage={language}>
        <ToastProvider>
          <DialogProvider>
            <AuthProvider>
              <StatusProvider>{children}</StatusProvider>
            </AuthProvider>
          </DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

function createApi(config: WifiConfig = WIFI_CONFIG) {
  return createGatewayApiStub({
    token: vi.fn(() => 'valid-token'),
    authState: vi.fn(async () => ({ using_default: false })),
    status: vi.fn(async () => STATUS_FIXTURE),
    getWifi: vi.fn(async () => config),
    putWifi: vi.fn(async () => ({ applied: true })),
    wifiScan: vi.fn(async () => ({ networks: [] })),
  });
}

describe('WifiPage', () => {
  afterEach(cleanup);

  beforeEach(() => {
    window.localStorage.clear();
    window.location.hash = '#/wifi';
  });

  it('热点与客户端模式只显示对应表单，扫描仅在客户端可用', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><WifiPage /></Providers>);

    const apMode = await screen.findByRole('button', { name: '热点' });
    expect(apMode).toHaveAttribute('aria-pressed', 'true');
    expect(screen.getByLabelText('热点 SSID')).toBeInTheDocument();
    expect(screen.queryByLabelText('上行 SSID')).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: '扫描' })).not.toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: '客户端' }));
    expect(screen.getByLabelText('上行 SSID')).toBeInTheDocument();
    expect(screen.queryByLabelText('热点 SSID')).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: '扫描' })).toBeInTheDocument();
    expect(api.status).toHaveBeenCalledTimes(1);
  });

  it('扫描依次呈现未扫描、加载、失败、空和成功，并允许重试与加入', async () => {
    const user = userEvent.setup();
    let rejectFirst: ((error: Error) => void) | undefined;
    const wifiScan = vi
      .fn()
      .mockImplementationOnce(() => new Promise((_resolve, reject) => { rejectFirst = reject; }))
      .mockResolvedValueOnce({ networks: [] })
      .mockResolvedValueOnce({ networks: [{ ssid: 'MANTHINK-5G', rssi: -46, channel: 6, authmode: 'wpa2' }] });
    const api = createApi({ ...WIFI_CONFIG, sta: { ...WIFI_CONFIG.sta, enabled: true } });
    api.wifiScan = wifiScan;
    render(<Providers api={api}><WifiPage /></Providers>);

    expect(await screen.findByText('点击“扫描”发现附近的 Wi-Fi')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: '扫描' }));
    expect(screen.getByRole('status')).toHaveTextContent('正在扫描附近网络');

    await act(async () => rejectFirst?.(new Error('radio busy')));
    const failureHeading = await screen.findByRole('heading', { name: '扫描失败' });
    const failure = failureHeading.closest('[role="alert"]');
    expect(failure).not.toBeNull();
    expect(within(failure as HTMLElement).getByText('radio busy')).toBeInTheDocument();
    await user.click(within(failure as HTMLElement).getByRole('button', { name: '重试扫描' }));
    expect(await screen.findByText('未发现任何网络')).toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: '扫描' }));
    const row = await screen.findByRole('row', { name: /MANTHINK-5G.*-46.*6.*wpa2/ });
    await user.click(within(row).getByRole('button', { name: '加入' }));
    expect(screen.getByLabelText('上行 SSID')).toHaveValue('MANTHINK-5G');
  });

  it('对出厂 SSID 显示唯一化警告，并可一键填入推荐值', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><WifiPage /></Providers>);

    const warning = await screen.findByRole('alert');
    expect(warning).toHaveTextContent('当前热点还是出厂默认 SSID');
    expect(warning).toHaveTextContent('GD6-5A53012A00000288');
    await user.click(within(warning).getByRole('button', { name: '一键填入' }));
    expect(screen.getByLabelText('热点 SSID')).toHaveValue('GD6-5A53012A00000288');
  });

  it('默认处于客户端模式时仍显示出厂 SSID 唯一化警告', async () => {
    const api = createApi({ ...WIFI_CONFIG, sta: { ...WIFI_CONFIG.sta, enabled: true } });
    render(<Providers api={api}><WifiPage /></Providers>);

    const warningTitle = await screen.findByText('当前热点还是出厂默认 SSID（LGW-Config）。');
    const warning = warningTitle.closest('[role="alert"]');
    expect(warning).not.toBeNull();
    expect(within(warning as HTMLElement).getByText('GD6-5A53012A00000288')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: '客户端' })).toHaveAttribute('aria-pressed', 'true');
  });

  it('共享状态加载和未知时不把 Wi-Fi 上行误报为未连接', async () => {
    let resolveStatus: ((value: GatewayStatus) => void) | undefined;
    const api = createApi();
    api.status = vi.fn(() => new Promise<GatewayStatus>((resolve) => { resolveStatus = resolve; }));
    render(<Providers api={api}><WifiPage /></Providers>);

    expect(screen.getByText('正在加载…')).toBeInTheDocument();
    expect(screen.queryByText('未连接')).not.toBeInTheDocument();

    await waitFor(() => expect(api.status).toHaveBeenCalledOnce());
    await act(async () => {
      resolveStatus?.({ ...STATUS_FIXTURE, wifi_ap: undefined as never });
    });
    expect(await screen.findByText('未知')).toBeInTheDocument();
    expect(screen.queryByText('未连接')).not.toBeInTheDocument();
  });

  it('共享状态失败时显示本地化错误和技术详情，并可重试恢复', async () => {
    const user = userEvent.setup();
    const api = createApi();
    api.status = vi
      .fn()
      .mockRejectedValueOnce(new Error('status endpoint unavailable'))
      .mockResolvedValueOnce(STATUS_FIXTURE);
    render(<Providers api={api}><WifiPage /></Providers>);

    const heading = await screen.findByRole('heading', { name: '加载失败' });
    const alert = heading.closest('[role="alert"]');
    expect(alert).not.toBeNull();
    expect(within(alert as HTMLElement).getByText('status endpoint unavailable')).toBeInTheDocument();
    expect(screen.queryByText('未连接')).not.toBeInTheDocument();

    await user.click(within(alert as HTMLElement).getByRole('button', { name: '重试' }));
    expect(await screen.findByText('未连接')).toBeInTheDocument();
    expect(api.status).toHaveBeenCalledTimes(2);
  });

  it('空密码和脱敏占位符完全省略，STA 新密码只位于 sta 内', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><WifiPage /></Providers>);

    const apPassword = await screen.findByLabelText('热点密码');
    expect(apPassword).toHaveAttribute('placeholder', '••••••••');
    await user.click(screen.getByRole('button', { name: '客户端' }));
    const staPassword = screen.getByLabelText('上行密码');
    expect(staPassword).toHaveAttribute('placeholder', '••••••••');
    await user.type(screen.getByLabelText('上行 SSID'), 'Office-WiFi');
    await user.click(screen.getByRole('button', { name: '保存' }));

    await waitFor(() => expect(api.putWifi).toHaveBeenCalledOnce());
    let payload = vi.mocked(api.putWifi).mock.calls[0]?.[0];
    expect(payload).not.toHaveProperty('password');
    expect(payload?.sta).not.toHaveProperty('password');

    await user.type(staPassword, 'station-secret');
    await user.click(screen.getByRole('button', { name: '保存' }));
    await waitFor(() => expect(api.putWifi).toHaveBeenCalledTimes(2));
    payload = vi.mocked(api.putWifi).mock.calls[1]?.[0];
    expect(payload).not.toHaveProperty('password');
    expect(payload?.sta).toMatchObject({ enabled: true, ssid: 'Office-WiFi', password: 'station-secret' });
  });

  it('保存进行中锁定模式和相关控件，成功后界面与已保存快照保持一致', async () => {
    const user = userEvent.setup();
    let resolveSave: (() => void) | undefined;
    const putWifi = vi.fn((_body: WifiUpdate) => new Promise<{ applied: true }>((resolve) => {
      resolveSave = () => resolve({ applied: true });
    }));
    const api = createApi();
    api.putWifi = putWifi;
    api.wifiScan = vi.fn(async () => { throw new Error('scan unavailable'); });
    render(<Providers api={api}><WifiPage /></Providers>);

    const clientMode = await screen.findByRole('button', { name: '客户端' });
    const hotspotMode = screen.getByRole('button', { name: '热点' });
    await user.click(clientMode);
    await user.click(screen.getByRole('button', { name: '扫描' }));
    const scanFailure = await screen.findByRole('heading', { name: '扫描失败' });
    const scanRetry = within(scanFailure.closest('[role="alert"]') as HTMLElement).getByRole('button', { name: '重试扫描' });
    await user.type(screen.getByLabelText('上行 SSID'), 'Office-WiFi');
    await user.type(screen.getByLabelText('上行密码'), 'station-secret');
    await user.click(screen.getByRole('button', { name: '保存' }));
    await waitFor(() => expect(putWifi).toHaveBeenCalledOnce());

    expect(screen.getByRole('checkbox', { name: '启用 Wi-Fi' })).toBeDisabled();
    expect(clientMode).toBeDisabled();
    expect(hotspotMode).toBeDisabled();
    expect(screen.getByLabelText('上行 SSID')).toBeDisabled();
    expect(screen.getByLabelText('上行密码')).toBeDisabled();
    expect(screen.getByRole('button', { name: '扫描' })).toBeDisabled();
    expect(scanRetry).toBeDisabled();
    expect(screen.getByRole('button', { name: '一键填入' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重置' })).toBeDisabled();
    await user.click(hotspotMode);
    expect(clientMode).toHaveAttribute('aria-pressed', 'true');

    resolveSave?.();
    await waitFor(() => expect(screen.getByRole('button', { name: '保存' })).not.toBeDisabled());
    expect(clientMode).toHaveAttribute('aria-pressed', 'true');
    expect(screen.getByLabelText('上行 SSID')).toHaveValue('Office-WiFi');
    expect(screen.getByLabelText('上行密码')).toHaveValue('');
    expect(putWifi.mock.calls[0]?.[0]?.sta).toMatchObject({ enabled: true, ssid: 'Office-WiFi', password: 'station-secret' });
  });

  it('任务 5 的所有可见文案在四种语言目录中完整且非空', () => {
    const keys = Object.keys(catalogs.zh).filter((key) => /^(ethernet|wifi|cellular)\./.test(key));
    expect(keys).toHaveLength(137);
    for (const language of LANGUAGES) {
      for (const key of keys) {
        expect(catalogs[language][key as keyof typeof catalogs.zh]).toBeTruthy();
      }
    }
  });

  it.each([
    ['ja', 'ホットスポットは工場出荷時の SSID（LGW-Config）のままです。'],
    ['es', 'El punto de acceso aún usa el SSID de fábrica (LGW-Config).'],
  ] as const)('%s 界面渲染实际 locale 文案而不是 English 回退', async (language, expected) => {
    const api = createApi();
    render(<Providers api={api} language={language}><WifiPage /></Providers>);

    expect(await screen.findByText(expected)).toBeInTheDocument();
    expect(screen.queryByText(catalogs.en['wifi.factoryTitle'])).not.toBeInTheDocument();
  });

  it('卸载时中止进行中的扫描，旧响应不能再更新页面', async () => {
    const user = userEvent.setup();
    let scanSignal: AbortSignal | undefined;
    const api = createApi({ ...WIFI_CONFIG, sta: { ...WIFI_CONFIG.sta, enabled: true } });
    api.wifiScan = vi.fn((signal?: AbortSignal): Promise<WifiScanResponse> => {
      scanSignal = signal;
      return new Promise<WifiScanResponse>(() => undefined);
    });
    const view = render(<Providers api={api}><WifiPage /></Providers>);

    await screen.findByText('点击“扫描”发现附近的 Wi-Fi');
    await user.click(screen.getByRole('button', { name: '扫描' }));
    await waitFor(() => expect(api.wifiScan).toHaveBeenCalledOnce());
    view.unmount();
    expect(scanSignal?.aborted).toBe(true);
  });
});
