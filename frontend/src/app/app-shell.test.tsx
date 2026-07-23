import { act, cleanup, render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { useState, type ReactNode } from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../api/context';
import type { GatewayApi } from '../api/endpoints';
import type { AuthState, GatewayStatus } from '../api/types';
import { DialogProvider } from '../components/Dialog';
import { ToastProvider } from '../components/Toast';
import { I18nProvider } from '../i18n/I18nProvider';
import { AuthProvider, useAuth } from './AuthProvider';
import { AppShell, selectLocalIp } from './AppShell';
import type { RouteKey } from './routes';
import { StatusProvider, useGatewayStatus } from './StatusProvider';
import { createGatewayApiStub, STATUS_FIXTURE } from './task4-test-fixtures';

interface Deferred<T> {
  promise: Promise<T>;
  resolve: (value: T) => void;
  reject: (reason: unknown) => void;
}

function deferred<T>(): Deferred<T> {
  let resolve!: (value: T) => void;
  let reject!: (reason: unknown) => void;
  const promise = new Promise<T>((accept, decline) => {
    resolve = accept;
    reject = decline;
  });
  return { promise, resolve, reject };
}

function Providers({ api, children }: { api: GatewayApi; children: ReactNode }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage="zh">
        <ToastProvider>
          <DialogProvider>
            <AuthProvider>{children}</AuthProvider>
          </DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

function AuthProbe() {
  const auth = useAuth();
  return <div>{`${auth.status}:${auth.desiredRoute}:${auth.authState?.using_default ?? 'unknown'}`}</div>;
}

function LogoutProbe() {
  const auth = useAuth();
  return <button type="button" onClick={() => void auth.logout()}>{auth.status === 'authenticated' ? 'logout' : auth.status}</button>;
}

function StatusProbe() {
  const { status, error } = useGatewayStatus();
  return <div>{`${status?.system.model ?? 'none'}:${error ? 'error' : 'ok'}`}</div>;
}

afterEach(() => {
  cleanup();
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

function useNarrowViewport() {
  vi.stubGlobal('matchMedia', vi.fn((query: string) => ({
    matches: query === '(max-width: 900px)',
    media: query,
    onchange: null,
    addEventListener: vi.fn(),
    removeEventListener: vi.fn(),
    addListener: vi.fn(),
    removeListener: vi.fn(),
    dispatchEvent: vi.fn(() => true),
  } satisfies MediaQueryList)));
}

function useWideViewport() {
  vi.stubGlobal('matchMedia', vi.fn((query: string) => ({
    matches: false,
    media: query,
    onchange: null,
    addEventListener: vi.fn(),
    removeEventListener: vi.fn(),
    addListener: vi.fn(),
    removeListener: vi.fn(),
    dispatchEvent: vi.fn(() => true),
  } satisfies MediaQueryList)));
}

describe('AuthProvider', () => {
  beforeEach(() => {
    window.localStorage.clear();
    document.documentElement.removeAttribute('data-theme');
    window.location.hash = '#/wifi';
  });

  it('does not trust a stored token until authState resolves', async () => {
    const validation = deferred<AuthState>();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'stored-token'),
      authState: vi.fn(() => validation.promise),
    });

    render(
      <Providers api={api}>
        <AuthProbe />
      </Providers>,
    );

    expect(screen.getByText('checking:wifi:unknown')).toBeInTheDocument();
    validation.resolve({ using_default: true });
    expect(await screen.findByText('authenticated:wifi:true')).toBeInTheDocument();
  });

  it('restores a persisted theme before an anonymous login is rendered', async () => {
    window.localStorage.setItem('gd6.theme', 'dark');
    const api = createGatewayApiStub({ token: vi.fn(() => '') });

    render(
      <Providers api={api}>
        <AuthProbe />
      </Providers>,
    );

    expect(await screen.findByText('anonymous:wifi:unknown')).toBeInTheDocument();
    expect(document.documentElement).toHaveAttribute('data-theme', 'dark');
  });

  it('clears an invalid restored token and becomes anonymous', async () => {
    const setToken = vi.fn();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'expired-token'),
      setToken,
      authState: vi.fn(async () => {
        throw new Error('expired');
      }),
    });

    render(
      <Providers api={api}>
        <AuthProbe />
      </Providers>,
    );

    expect(await screen.findByText('anonymous:wifi:unknown')).toBeInTheDocument();
    expect(setToken).toHaveBeenCalledWith(null);
  });

  it('returns to anonymous on the shared unauthorized callback and preserves the route', async () => {
    let unauthorized = () => undefined;
    const setToken = vi.fn();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      setToken,
      authState: vi.fn(async () => ({ using_default: false })),
      onUnauthorized: vi.fn((listener) => {
        unauthorized = listener;
        return () => undefined;
      }),
    });

    render(
      <Providers api={api}>
        <AuthProbe />
      </Providers>,
    );

    expect(await screen.findByText('authenticated:wifi:false')).toBeInTheDocument();
    act(() => unauthorized());
    expect(screen.getByText('anonymous:wifi:unknown')).toBeInTheDocument();
    expect(setToken).toHaveBeenLastCalledWith(null);
  });

  it('canonicalizes a legacy desired route while authentication is pending', () => {
    window.location.hash = '#/lte';
    const validation = deferred<AuthState>();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'stored-token'),
      authState: vi.fn(() => validation.promise),
    });

    render(
      <Providers api={api}>
        <AuthProbe />
      </Providers>,
    );

    expect(screen.getByText('checking:cellular:unknown')).toBeInTheDocument();
  });

  it('invokes the device logout endpoint and clears the local session even if the endpoint fails', async () => {
    const user = userEvent.setup();
    const logout = vi.fn(async () => {
      throw new Error('device already offline');
    });
    const setToken = vi.fn();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      setToken,
      authState: vi.fn(async () => ({ using_default: false })),
      logout,
    });

    render(
      <Providers api={api}>
        <LogoutProbe />
      </Providers>,
    );

    await user.click(await screen.findByRole('button', { name: 'logout' }));
    expect(logout).toHaveBeenCalledTimes(1);
    expect(await screen.findByRole('button', { name: 'anonymous' })).toBeInTheDocument();
    expect(setToken).toHaveBeenLastCalledWith(null);
  });
});

describe('StatusProvider', () => {
  it('polls every ten seconds only while authenticated and retains the last snapshot on failure', async () => {
    vi.useFakeTimers();
    let unauthorized = () => undefined;
    const status = vi
      .fn<(signal?: AbortSignal) => Promise<GatewayStatus>>()
      .mockResolvedValueOnce(STATUS_FIXTURE)
      .mockRejectedValueOnce(new Error('temporary status failure'));
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status,
      onUnauthorized: vi.fn((listener) => {
        unauthorized = listener;
        return () => undefined;
      }),
    });

    render(
      <Providers api={api}>
        <StatusProvider>
          <StatusProbe />
        </StatusProvider>
      </Providers>,
    );

    await act(async () => Promise.resolve());
    await act(async () => Promise.resolve());
    expect(screen.getByText('GDI618:ok')).toBeInTheDocument();

    await act(async () => {
      vi.advanceTimersByTime(10_000);
      await Promise.resolve();
    });
    expect(screen.getByText('GDI618:error')).toBeInTheDocument();
    expect(status).toHaveBeenCalledTimes(2);

    act(() => unauthorized());
    act(() => vi.advanceTimersByTime(20_000));
    expect(status).toHaveBeenCalledTimes(2);
  });
});

describe('AppShell', () => {
  beforeEach(() => {
    window.localStorage.clear();
    document.documentElement.removeAttribute('data-theme');
    window.location.hash = '#/overview';
  });

  it('derives the local IP using Ethernet, STA, then AP precedence', () => {
    expect(selectLocalIp(STATUS_FIXTURE)).toBe('192.168.1.210');
    const withoutEthernet = {
      ...STATUS_FIXTURE,
      ethernet: { ...STATUS_FIXTURE.ethernet, connected: false },
      wifi_ap: {
        ...STATUS_FIXTURE.wifi_ap,
        sta_connected: true,
        sta_ip: '10.0.0.42',
      },
    };
    expect(selectLocalIp(withoutEthernet)).toBe('10.0.0.42');
    expect(
      selectLocalIp({
        ...withoutEthernet,
        wifi_ap: { ...withoutEthernet.wifi_ap, sta_connected: false, sta_ip: '' },
      }),
    ).toBe('192.168.4.1');
  });

  it('renders semantic navigation and status, persists controls, and confirms reboot impact', async () => {
    useWideViewport();
    const user = userEvent.setup();
    const onNavigate = vi.fn();
    const restart = vi.fn(async () => ({ restarting: true }));
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      restart,
    });

    render(
      <Providers api={api}>
        <StatusProvider>
          <AppShell activeRoute="wifi" onNavigate={onNavigate}>
            <h1>Wi-Fi page content</h1>
          </AppShell>
        </StatusProvider>
      </Providers>,
    );

    expect(await screen.findByText('LoRa 已连接')).toBeInTheDocument();
    expect(screen.getByText('192.168.1.210')).toBeInTheDocument();
    expect(screen.getByText('5a53012a00000288')).toBeInTheDocument();
    expect(screen.getByRole('navigation', { name: '主导航' })).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'Wi-Fi' })).toHaveAttribute('aria-current', 'page');
    expect(screen.queryByRole('button', { name: '打开导航' })).not.toBeInTheDocument();

    const language = screen.getByRole('combobox', { name: '语言' });
    expect(language.querySelectorAll('option')).toHaveLength(4);
    await user.selectOptions(language, 'es');
    expect(window.localStorage.getItem('gd6.language')).toBe('es');
    expect(screen.getByRole('button', { name: 'Reiniciar gateway' })).toBeInTheDocument();

    const themeButton = screen.getByRole('button', { name: 'Cambiar al tema oscuro' });
    expect(themeButton).toHaveAttribute('title', 'Cambiar al tema oscuro');
    expect(themeButton).toHaveAttribute('aria-pressed', 'false');
    await user.click(themeButton);
    expect(document.documentElement).toHaveAttribute('data-theme', 'dark');
    expect(window.localStorage.getItem('gd6.theme')).toBe('dark');
    expect(themeButton).toHaveAttribute('aria-pressed', 'true');
    expect(themeButton).toHaveAccessibleName('Cambiar al tema claro');
    expect(themeButton).toHaveAttribute('title', 'Cambiar al tema claro');

    await user.click(screen.getByRole('button', { name: 'Reiniciar gateway' }));
    expect(screen.getByRole('dialog')).toHaveTextContent('LoRa');
    expect(screen.getByRole('dialog')).toHaveTextContent(/web/i);
    expect(screen.getByRole('dialog')).toHaveTextContent('30–90');
    await user.click(screen.getByRole('button', { name: 'Cancelar' }));
    expect(restart).not.toHaveBeenCalled();
  });

  it('opens the mobile navigation, closes it after navigation, and moves focus to page content', async () => {
    useNarrowViewport();
    const user = userEvent.setup();
    const onNavigate = vi.fn();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
    });

    render(
      <Providers api={api}>
        <StatusProvider>
          <AppShell activeRoute="overview" onNavigate={onNavigate}>
            <h1>Overview content</h1>
          </AppShell>
        </StatusProvider>
      </Providers>,
    );

    const menuButton = await screen.findByRole('button', { name: '打开导航' });
    expect(screen.queryByRole('navigation', { name: '主导航' })).not.toBeInTheDocument();
    menuButton.focus();
    await user.tab();
    expect(screen.getByRole('combobox', { name: '语言' })).toHaveFocus();
    menuButton.focus();
    await user.click(menuButton);
    expect(menuButton).toHaveAttribute('aria-expanded', 'true');
    expect(screen.getByRole('navigation', { name: '主导航' })).toBeInTheDocument();
    expect(screen.getByRole('link', { name: '概览' })).toHaveFocus();

    await user.keyboard('{Escape}');
    expect(menuButton).toHaveAttribute('aria-expanded', 'false');
    expect(screen.queryByRole('navigation', { name: '主导航' })).not.toBeInTheDocument();
    expect(menuButton).toHaveFocus();

    await user.click(menuButton);
    const closeButtons = screen.getAllByRole('button', { name: '关闭导航' });
    await user.click(closeButtons[closeButtons.length - 1]!);
    expect(menuButton).toHaveAttribute('aria-expanded', 'false');
    expect(menuButton).toHaveFocus();

    await user.click(menuButton);
    await user.click(screen.getByRole('link', { name: 'Wi-Fi' }));
    expect(onNavigate).toHaveBeenCalledWith('wifi');
    expect(menuButton).toHaveAttribute('aria-expanded', 'false');
    expect(screen.queryByRole('navigation', { name: '主导航' })).not.toBeInTheDocument();
    expect(screen.getByRole('main')).toHaveFocus();
  });

  it('focuses the main landmark from the skip link without changing the route hash', async () => {
    useWideViewport();
    window.location.hash = '#/wifi';
    const user = userEvent.setup();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
    });

    render(
      <Providers api={api}>
        <StatusProvider>
          <AppShell activeRoute="wifi" onNavigate={() => undefined}>
            <h1>Wi-Fi page content</h1>
          </AppShell>
        </StatusProvider>
      </Providers>,
    );

    await user.click(await screen.findByRole('link', { name: '跳到页面内容' }));
    expect(window.location.hash).toBe('#/wifi');
    expect(screen.getByRole('main')).toHaveFocus();
  });

  it('keeps reboot API diagnostics separate from localized primary error copy', async () => {
    const user = userEvent.setup();
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
      restart: vi.fn(async () => { throw new Error('ESP restart transport failed'); }),
    });

    render(
      <Providers api={api}>
        <StatusProvider>
          <AppShell activeRoute="overview" onNavigate={() => undefined}>
            <h1>Overview</h1>
          </AppShell>
        </StatusProvider>
      </Providers>,
    );

    await user.click(await screen.findByRole('button', { name: '重启网关' }));
    const dialog = screen.getByRole('dialog');
    await user.click(within(dialog).getByRole('button', { name: '确认重启' }));

    const alert = await screen.findByRole('alert');
    expect(within(alert).getByText('重启失败')).toBeInTheDocument();
    expect(within(alert).getByText('无法完成重启，请重试。')).toBeInTheDocument();
    expect(within(alert).getByText('技术详情')).toBeInTheDocument();
    expect(within(alert).getByText('ESP restart transport failed')).toBeInTheDocument();
  });

  it('contains page render failures without removing the authenticated shell', async () => {
    const consoleError = vi.spyOn(console, 'error').mockImplementation(() => undefined);
    const preventExpectedWindowError = (event: ErrorEvent) => event.preventDefault();
    window.addEventListener('error', preventExpectedWindowError);
    const api = createGatewayApiStub({
      token: vi.fn(() => 'valid-token'),
      authState: vi.fn(async () => ({ using_default: false })),
      status: vi.fn(async () => STATUS_FIXTURE),
    });

    function BrokenPage() {
      const [broken] = useState(true);
      if (broken) throw new Error('page render failed');
      return null;
    }

    const { rerender } = render(
      <Providers api={api}>
        <StatusProvider>
          <AppShell activeRoute="overview" onNavigate={() => undefined}>
            <BrokenPage />
          </AppShell>
        </StatusProvider>
      </Providers>,
    );

    expect(await screen.findByText('页面无法显示')).toBeInTheDocument();
    expect(screen.getByRole('navigation', { name: '主导航' })).toBeInTheDocument();

    rerender(
      <Providers api={api}>
        <StatusProvider>
          <AppShell activeRoute={'wifi' satisfies RouteKey} onNavigate={() => undefined}>
            <h1>Healthy Wi-Fi page</h1>
          </AppShell>
        </StatusProvider>
      </Providers>,
    );
    expect(await screen.findByRole('heading', { name: 'Healthy Wi-Fi page' })).toBeInTheDocument();
    expect(screen.queryByText('页面无法显示')).not.toBeInTheDocument();
    window.removeEventListener('error', preventExpectedWindowError);
    consoleError.mockRestore();
  });
});
