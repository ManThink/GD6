import { act, cleanup, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import { AuthProvider } from '../../app/AuthProvider';
import { PageNavigationProvider, type PageNavigate } from '../../app/PageNavigation';
import { StatusProvider } from '../../app/StatusProvider';
import {
  CELLULAR_FIXTURE,
  createGatewayApiStub,
  STATUS_FIXTURE,
} from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import { NetworkStatusPage } from './NetworkStatusPage';

function Providers({ api, children, onNavigate = () => undefined }: { api: GatewayApi; children: ReactNode; onNavigate?: PageNavigate }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage="zh">
        <ToastProvider>
          <DialogProvider>
            <AuthProvider>
              <StatusProvider><PageNavigationProvider onNavigate={onNavigate}>{children}</PageNavigationProvider></StatusProvider>
            </AuthProvider>
          </DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

describe('NetworkStatusPage', () => {
  afterEach(() => {
    cleanup();
    vi.useRealTimers();
  });

  beforeEach(() => {
    window.localStorage.clear();
    window.location.hash = '#/netstatus';
  });

  it('distinguishes Ethernet, AP, STA, and cellular using read-only semantics', async () => {
    const user = userEvent.setup();
    const onNavigate = vi.fn();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    const { container } = render(
      <Providers api={api} onNavigate={onNavigate}>
        <NetworkStatusPage />
      </Providers>,
    );

    expect(await screen.findByRole('heading', { name: '有线网口 Ethernet' })).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: 'Wi-Fi' })).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: '蜂窝 Cellular' })).toBeInTheDocument();
    expect(container.querySelector('.network-card [data-icon="globe"]')).toBeInTheDocument();
    expect(container.querySelector('.network-card [data-icon="wifi"]')).toBeInTheDocument();
    expect(container.querySelector('.network-card [data-icon="cell"]')).toBeInTheDocument();
    expect(container.querySelector('.interface-card [data-icon="link"]')).toBeInTheDocument();
    expect(screen.getAllByText('当前上行')).toHaveLength(1);
    expect(screen.getAllByText('192.168.1.210').length).toBeGreaterThan(0);
    expect(screen.getAllByText('GD6-5A53012A00000288').length).toBeGreaterThan(0);
    expect(screen.getAllByText('未启用').length).toBeGreaterThan(0);
    expect(screen.getAllByText('10.23.45.67').length).toBeGreaterThan(0);
    expect(screen.getByRole('row', { name: /ETH.*UP.*192\.168\.1\.210/ })).toBeInTheDocument();
    expect(screen.getByRole('row', { name: /AP.*UP.*192\.168\.4\.1/ })).toBeInTheDocument();
    expect(screen.getByRole('row', { name: /STA.*DOWN/ })).toBeInTheDocument();
    expect(screen.getByRole('row', { name: /PPP.*UP.*10\.23\.45\.67/ })).toBeInTheDocument();
    expect(container.querySelector('input[disabled], select[disabled], textarea[disabled]')).toBeNull();

    await user.click(screen.getByRole('button', { name: /Wi-Fi.*进入设置/ }));
    expect(onNavigate).toHaveBeenCalledWith('wifi');
  });

  it('renders cellular as unavailable when the modem is absent', async () => {
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => ({ ...CELLULAR_FIXTURE, modem_present: false })),
    });

    render(
      <Providers api={api}>
        <NetworkStatusPage />
      </Providers>,
    );

    expect(await screen.findByText('未检测到 4G 模块')).toBeInTheDocument();
    expect(screen.getByRole('row', { name: /PPP.*DOWN.*无模块/ })).toBeInTheDocument();
  });

  it('reports the cellular loading state in the PPP row without claiming the module is absent', async () => {
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(() => new Promise<never>(() => undefined)),
    });

    render(
      <Providers api={api}>
        <NetworkStatusPage />
      </Providers>,
    );

    const pppRow = await screen.findByRole('row', { name: /PPP.*DOWN.*正在加载/ });
    expect(pppRow).not.toHaveTextContent('无模块');
  });

  it('reports a cellular timeout in the PPP row without claiming the module is absent', async () => {
    vi.useFakeTimers();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(() => new Promise<never>(() => undefined)),
    });

    render(
      <Providers api={api}>
        <NetworkStatusPage />
      </Providers>,
    );

    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(screen.getByRole('row', { name: /PPP.*DOWN.*正在加载/ })).toBeInTheDocument();
    await act(async () => vi.advanceTimersByTimeAsync(10_000));
    const pppRow = screen.getByRole('row', { name: /PPP.*DOWN.*请求已超时/ });
    expect(pppRow).not.toHaveTextContent('无模块');
  });

  it('renders omitted DHCP mode as localized unknown in both summaries', async () => {
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => ({
        ...STATUS_FIXTURE,
        ethernet: { ...STATUS_FIXTURE.ethernet, ip: undefined, is_dhcp: undefined },
      })),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    render(
      <Providers api={api}>
        <NetworkStatusPage />
      </Providers>,
    );

    expect((await screen.findAllByText(/未知/)).length).toBeGreaterThanOrEqual(2);
    expect(screen.getByRole('row', { name: /ETH.*UP.*—.*未知/ })).toBeInTheDocument();
    expect(screen.queryByText(/Static/)).not.toBeInTheDocument();
  });

  it('localizes cellular enums and refreshes shared and independent status after failure', async () => {
    const user = userEvent.setup();
    const status = vi.fn(async () => STATUS_FIXTURE);
    const cellularStatus = vi
      .fn()
      .mockRejectedValueOnce(new Error('AT+CEREG failed'))
      .mockResolvedValueOnce({
        ...CELLULAR_FIXTURE,
        sim_state: 'absent',
        reg_state: 'searching',
        ppp_connected: false,
      });
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status,
      cellularStatus,
    });

    render(
      <Providers api={api}>
        <NetworkStatusPage />
      </Providers>,
    );

    expect(await screen.findAllByText('蜂窝状态加载失败')).toHaveLength(2);
    expect(screen.getByText('技术详情')).toBeInTheDocument();
    expect(screen.getByText('AT+CEREG failed')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: '重试蜂窝状态' })).toBeInTheDocument();
    expect(screen.getByRole('row', { name: /PPP.*DOWN.*蜂窝状态加载失败/ })).toBeInTheDocument();
    expect(screen.getByRole('row', { name: /PPP/ })).not.toHaveTextContent('无模块');

    await user.click(screen.getByRole('button', { name: '刷新' }));
    expect(await screen.findByText('未插卡')).toBeInTheDocument();
    expect(screen.getByText('正在搜索网络')).toBeInTheDocument();
    expect(screen.queryByText(/absent|searching/)).not.toBeInTheDocument();
    expect(status).toHaveBeenCalledTimes(2);
    expect(cellularStatus).toHaveBeenCalledTimes(2);
  });

  it('renders a distinct empty state for an empty cellular response', async () => {
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => null as never),
    });

    render(
      <Providers api={api}>
        <NetworkStatusPage />
      </Providers>,
    );

    expect(await screen.findAllByText('当前没有可显示的数据。')).toHaveLength(2);
    expect(screen.getByRole('button', { name: '重试蜂窝状态' })).toBeInTheDocument();
    expect(screen.getByRole('row', { name: /PPP.*DOWN.*当前没有可显示的数据/ })).not.toHaveTextContent('无模块');
  });

  it('keeps the explicit onNavigate page prop compatible without a provider', async () => {
    const user = userEvent.setup();
    const onNavigate = vi.fn();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    render(
      <ApiProvider api={api}>
        <I18nProvider initialLanguage="zh">
          <ToastProvider>
            <DialogProvider>
              <AuthProvider>
                <StatusProvider><NetworkStatusPage onNavigate={onNavigate} /></StatusProvider>
              </AuthProvider>
            </DialogProvider>
          </ToastProvider>
        </I18nProvider>
      </ApiProvider>,
    );

    await user.click(await screen.findByRole('button', { name: /Wi-Fi.*进入设置/ }));
    expect(onNavigate).toHaveBeenCalledWith('wifi');
  });
});
