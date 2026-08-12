import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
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
import type { Language } from '../../i18n/catalog';
import { I18nProvider } from '../../i18n/I18nProvider';
import { OverviewPage } from './OverviewPage';

function Providers({
  api,
  children,
  onNavigate = () => undefined,
  navigationProvider = true,
  language = 'zh',
}: {
  api: GatewayApi;
  children: ReactNode;
  onNavigate?: PageNavigate;
  navigationProvider?: boolean;
  language?: Language;
}) {
  const content = navigationProvider
    ? <PageNavigationProvider onNavigate={onNavigate}>{children}</PageNavigationProvider>
    : children;
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage={language}>
        <ToastProvider>
          <DialogProvider>
            <AuthProvider>
              <StatusProvider>{content}</StatusProvider>
            </AuthProvider>
          </DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

describe('OverviewPage', () => {
  afterEach(() => {
    cleanup();
    vi.useRealTimers();
    vi.unstubAllGlobals();
    Reflect.deleteProperty(document, 'execCommand');
  });

  beforeEach(() => {
    window.localStorage.clear();
    window.location.hash = '#/overview';
  });

  it('renders the exact status snapshot, health percentages, warning, and typed quick links', async () => {
    const user = userEvent.setup();
    const onNavigate = vi.fn();
    const writeText = vi.fn(async () => undefined);
    vi.stubGlobal('navigator', { ...window.navigator, clipboard: { writeText } });
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: true })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    const { container } = render(
      <Providers api={api} onNavigate={onNavigate}>
        <OverviewPage />
      </Providers>,
    );

    expect(await screen.findByText('GDI618')).toBeInTheDocument();
    expect(screen.getByText('v1.4.2')).toBeInTheDocument();
    expect(screen.getByText('AS923')).toBeInTheDocument();
    expect(screen.getByText('2 小时 21 分')).toBeInTheDocument();
    expect(screen.getByText('44%')).toBeInTheDocument();
    expect(screen.getByText('18%')).toBeInTheDocument();
    expect(screen.getByText('thinklink.manthink.cn')).toBeInTheDocument();
    expect(screen.getByText('192.168.1.210')).toBeInTheDocument();
    expect(screen.getByText(/GD6-5A53012A00000288/)).toBeInTheDocument();
    expect(screen.getByText(/当前仍在使用出厂默认密码/)).toBeInTheDocument();
    expect(container.querySelectorAll('.wc-quick-item svg[data-icon]')).toHaveLength(4);
    expect(container.querySelector('.card-header [data-icon="chip"]')).toBeInTheDocument();
    expect(container.querySelector('.card-header [data-icon="ns"]')).toBeInTheDocument();
    expect(container.querySelector('.card-header [data-icon="link"]')).toBeInTheDocument();
    expect(container.querySelector('.card-header [data-icon="pulse"]')).toBeInTheDocument();
    expect(container.querySelector('.gd-lock [data-icon="lock"]')).toBeInTheDocument();
    expect(container.querySelector('.wc-callout.warn [data-icon="alert"]')).toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: '用户管理' }));
    expect(onNavigate).toHaveBeenCalledWith('users');
    await user.click(screen.getByRole('button', { name: /配置有线网口 IP/ }));
    expect(onNavigate).toHaveBeenCalledWith('ethernet');
    expect(container.querySelectorAll('.wc-quick-item')).toHaveLength(4);
    await user.click(screen.getByRole('button', { name: '复制网关 EUI' }));
    expect(writeText).toHaveBeenCalledWith('5a53012a00000288');
    await user.click(screen.getByRole('button', { name: '配置 LoRaWAN 上行' }));
    expect(onNavigate).toHaveBeenCalledWith('lns');
    await user.click(screen.getByRole('button', { name: '查看网络状态详情' }));
    expect(onNavigate).toHaveBeenCalledWith('netstatus');
  });

  it('does not misreport an omitted DHCP flag as static configuration', async () => {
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
        <OverviewPage />
      </Providers>,
    );

    expect(await screen.findByText('未知')).toBeInTheDocument();
    expect(screen.getByText('—')).toBeInTheDocument();
    expect(screen.queryByText('Static')).not.toBeInTheDocument();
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
      <Providers api={api} navigationProvider={false}>
        <OverviewPage onNavigate={onNavigate} />
      </Providers>,
    );

    await user.click(await screen.findByRole('button', { name: /配置有线网口 IP/ }));
    expect(onNavigate).toHaveBeenCalledWith('ethernet');
  });

  it('localizes cellular state and keeps API diagnostics secondary', async () => {
    const cellularStatus = vi
      .fn()
      .mockResolvedValueOnce({ ...CELLULAR_FIXTURE, sim_state: 'pin_required', ppp_connected: false })
      .mockRejectedValueOnce(new Error('AT port unreachable'));
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus,
    });

    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );

    expect(await screen.findByText('需要 PIN 码')).toBeInTheDocument();
    expect(screen.queryByText(/pin_required/)).not.toBeInTheDocument();

    cleanup();
    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );
    expect(await screen.findByText('蜂窝状态加载失败')).toBeInTheDocument();
    expect(screen.getByText('技术详情')).toBeInTheDocument();
    expect(screen.getByText('AT port unreachable')).toBeInTheDocument();
  });

  it('retries a failed cellular summary and recovers with successful data', async () => {
    const user = userEvent.setup();
    const cellularStatus = vi
      .fn()
      .mockRejectedValueOnce(new Error('AT port unreachable'))
      .mockResolvedValueOnce(CELLULAR_FIXTURE);
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus,
    });

    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );

    const primaryMessage = await screen.findByText('蜂窝状态加载失败');
    expect(primaryMessage).not.toHaveTextContent('AT port unreachable');
    await user.click(screen.getByRole('button', { name: '重试' }));

    expect(await screen.findByText(/10\.23\.45\.67/)).toBeInTheDocument();
    expect(cellularStatus).toHaveBeenCalledTimes(2);
  });

  it('shows a retry action after a cellular timeout and recovers on retry', async () => {
    vi.useFakeTimers();
    const cellularStatus = vi
      .fn()
      .mockImplementationOnce(() => new Promise(() => undefined))
      .mockResolvedValueOnce(CELLULAR_FIXTURE);
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus,
    });

    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );

    await act(async () => vi.advanceTimersByTimeAsync(0));
    await act(async () => vi.advanceTimersByTimeAsync(10_000));
    expect(screen.getByText('请求已超时，请重试。')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: '重试' }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(screen.getByText(/10\.23\.45\.67/)).toBeInTheDocument();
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
        <OverviewPage />
      </Providers>,
    );

    expect(await screen.findByText('当前没有可显示的数据。')).toBeInTheDocument();
  });

  it('keeps shared status diagnostics separate from localized loading failure copy', async () => {
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => { throw new Error('GET /api/status returned 503'); }),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );

    expect(await screen.findByText('无法加载此内容。')).toBeInTheDocument();
    expect(screen.getByText('技术详情')).toBeInTheDocument();
    expect(screen.getByText('GET /api/status returned 503')).toBeInTheDocument();
  });

  it.each([
    ['zh', '复制网关 EUI', '网关 EUI 已复制'],
    ['en', 'Copy gateway EUI', 'Gateway EUI copied'],
    ['ja', 'ゲートウェイ EUI をコピー', 'ゲートウェイ EUI をコピーしました'],
    ['es', 'Copiar EUI del gateway', 'EUI del gateway copiado'],
  ] as const)('shows localized %s success feedback after copying the EUI', async (language, buttonName, feedback) => {
    const user = userEvent.setup();
    const writeText = vi.fn(async () => undefined);
    vi.stubGlobal('navigator', { ...window.navigator, clipboard: { writeText } });
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    render(
      <Providers api={api} language={language}>
        <OverviewPage />
      </Providers>,
    );

    await user.click(await screen.findByRole('button', { name: buttonName }));
    expect(await screen.findByText(feedback)).toBeInTheDocument();
    expect(writeText).toHaveBeenCalledWith('5a53012a00000288');
  });

  it('uses the legacy copy fallback when the Clipboard API write is rejected', async () => {
    const user = userEvent.setup();
    const writeText = vi.fn(async () => { throw new Error('permission denied'); });
    const execCommand = vi.fn(() => true);
    vi.stubGlobal('navigator', { ...window.navigator, clipboard: { writeText } });
    Object.defineProperty(document, 'execCommand', { configurable: true, value: execCommand });
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );

    const copyButton = await screen.findByRole('button', { name: '复制网关 EUI' });
    await user.click(copyButton);
    expect(await screen.findByText('网关 EUI 已复制')).toBeInTheDocument();
    expect(writeText).toHaveBeenCalledWith('5a53012a00000288');
    expect(execCommand).toHaveBeenCalledWith('copy');
    expect(copyButton).toHaveFocus();
    expect(document.querySelector('textarea')).not.toBeInTheDocument();
  });

  it('shows localized failure feedback when both copy mechanisms fail', async () => {
    const user = userEvent.setup();
    const writeText = vi.fn(async () => { throw new Error('permission denied'); });
    const execCommand = vi.fn(() => false);
    vi.stubGlobal('navigator', { ...window.navigator, clipboard: { writeText } });
    Object.defineProperty(document, 'execCommand', { configurable: true, value: execCommand });
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );

    const copyButton = await screen.findByRole('button', { name: '复制网关 EUI' });
    await user.click(copyButton);
    expect(await screen.findByText('无法复制网关 EUI，请手动复制。')).toBeInTheDocument();
    expect(execCommand).toHaveBeenCalledWith('copy');
    expect(copyButton).toHaveFocus();
    expect(document.querySelector('textarea')).not.toBeInTheDocument();
  });

  it('uses the legacy copy fallback when the Clipboard API is unavailable', async () => {
    const user = userEvent.setup();
    const execCommand = vi.fn(() => {
      expect(document.querySelector('textarea')).toHaveValue('5a53012a00000288');
      return true;
    });
    vi.stubGlobal('navigator', { ...window.navigator, clipboard: undefined });
    Object.defineProperty(document, 'execCommand', { configurable: true, value: execCommand });
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    });

    render(
      <Providers api={api}>
        <OverviewPage />
      </Providers>,
    );

    const copyButton = await screen.findByRole('button', { name: '复制网关 EUI' });
    await user.click(copyButton);
    expect(await screen.findByText('网关 EUI 已复制')).toBeInTheDocument();
    expect(execCommand).toHaveBeenCalledWith('copy');
    expect(copyButton).toHaveFocus();
    expect(document.querySelector('textarea')).not.toBeInTheDocument();
  });
});
