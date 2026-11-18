import { cleanup, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';

import type { AuthState } from '../api/types';
import { CELLULAR_FIXTURE, createGatewayApiStub, STATUS_FIXTURE } from './task4-test-fixtures';
import { App } from './App';

const AUTHENTICATED: AuthState = { using_default: false };

function authenticatedApi() {
  return createGatewayApiStub({
    token: vi.fn(() => 'session-token'),
    authState: vi.fn(async () => AUTHENTICATED),
    status: vi.fn(async () => STATUS_FIXTURE),
    cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
  });
}

function setHash(hash: string) {
  window.history.replaceState(null, '', hash);
}

afterEach(() => {
  cleanup();
  window.localStorage.clear();
  setHash('#/overview');
  vi.restoreAllMocks();
});

describe('App', () => {
  it('shows authentication checking before login and returns to the requested Wi-Fi page', async () => {
    let rejectAuth!: (reason: Error) => void;
    const firstAuth = new Promise<AuthState>((_, reject) => {
      rejectAuth = reject;
    });
    const authState = vi.fn()
      .mockImplementationOnce(() => firstAuth)
      .mockResolvedValue(AUTHENTICATED);
    const api = createGatewayApiStub({
      token: vi.fn(() => 'expired-token'),
      authState,
      login: vi.fn(async () => ({ token: 'fresh-token', expires_in: 3_600 })),
      status: vi.fn(async () => STATUS_FIXTURE),
      getWifi: vi.fn(async () => Promise.reject(new Error('配置端点在本测试中无需返回'))),
    });
    setHash('#/wifi');

    render(<App api={api} />);

    expect(screen.getByRole('status')).toHaveTextContent('正在加载');
    expect(screen.queryByLabelText('访问密码')).not.toBeInTheDocument();

    rejectAuth(new Error('会话已过期'));
    const password = await screen.findByLabelText('访问密码');
    const user = userEvent.setup();
    await user.type(password, 'secret');
    await user.click(screen.getByRole('button', { name: '登录' }));

    expect(await screen.findByRole('link', { name: 'Wi-Fi' })).toHaveAttribute('aria-current', 'page');
    expect(document.querySelector('.wifi-page')).toBeInTheDocument();
  });

  it('maps all thirteen typed routes to their feature pages with one hashchange listener', async () => {
    const addEventListener = vi.spyOn(window, 'addEventListener');
    setHash('#/overview');
    render(<App api={authenticatedApi()} />);

    const pageSelectors = {
      overview: '.overview-page',
      lns: '.lns-page',
      radio: '.radio-page',
      netstatus: '.network-status-page',
      ethernet: '.ethernet-page',
      wifi: '.wifi-page',
      cellular: '.cellular-page',
      ntp: '.ntp-page',
      logs: '.logs-page',
      firmware: '.firmware-page',
      files: '.files-page',
      users: '.users-page',
      remote: '.remote-page',
    } as const;

    await waitFor(() => expect(document.querySelector(pageSelectors.overview)).toBeInTheDocument());
    for (const [route, selector] of Object.entries(pageSelectors)) {
      setHash(`#/${route}`);
      window.dispatchEvent(new HashChangeEvent('hashchange'));
      await waitFor(() => expect(document.querySelector(selector)).toBeInTheDocument());
    }

    expect(addEventListener.mock.calls.filter(([type]) => type === 'hashchange')).toHaveLength(1);
  });

  it.each([
    ['#/system', '#/overview', '.overview-page'],
    ['#/lte', '#/cellular', '.cellular-page'],
    ['#/not-a-route', '#/overview', '.overview-page'],
  ])('canonicalizes %s as %s', async (requested, canonical, selector) => {
    setHash(requested);
    render(<App api={authenticatedApi()} />);

    await waitFor(() => expect(document.querySelector(selector)).toBeInTheDocument());
    expect(window.location.hash).toBe(canonical);
  });

  it('logs out to the login page without accessing runtime mock or demo data', async () => {
    const fetchSpy = vi.spyOn(globalThis, 'fetch');
    const api = authenticatedApi();
    api.logout = vi.fn(async () => ({ ok: true }));
    setHash('#/overview');
    render(<App api={api} />);

    const user = userEvent.setup();
    await user.click(await screen.findByRole('button', { name: '退出登录' }));

    expect(await screen.findByLabelText('访问密码')).toBeInTheDocument();
    expect(api.logout).toHaveBeenCalledTimes(1);
    expect(fetchSpy).not.toHaveBeenCalled();
  });
});
