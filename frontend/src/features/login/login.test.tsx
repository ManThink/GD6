import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { useState, type ReactNode } from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import { AuthProvider, useAuth } from '../../app/AuthProvider';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import { catalogs, LANGUAGES } from '../../i18n/catalog';
import { LoginPage } from './LoginPage';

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

function LoginHarness() {
  const { status } = useAuth();
  if (status === 'checking') return <p>checking</p>;
  if (status === 'authenticated') return <p>authenticated</p>;
  return <LoginPage />;
}

function DesiredRouteProbe() {
  const { login } = useAuth();
  const [returnedRoute, setReturnedRoute] = useState('none');
  return <button type="button" onClick={() => void login('device password').then(setReturnedRoute)}>{returnedRoute}</button>;
}

describe('LoginPage', () => {
  afterEach(cleanup);

  beforeEach(() => {
    window.localStorage.clear();
    window.location.hash = '#/overview';
  });

  it('显示 ThinkLink 品牌、外部入口与固定 gwTool 标题，并在 Logo 加载失败时回退为文字', async () => {
    const api = createGatewayApiStub({ token: vi.fn(() => '') });
    const { container } = render(
      <Providers api={api}>
        <LoginHarness />
      </Providers>,
    );

    expect(await screen.findByRole('heading', { level: 2, name: 'gwTool' })).toBeInTheDocument();
    expect(screen.queryByRole('heading', { level: 2, name: 'Console' })).not.toBeInTheDocument();
    expect(container.querySelector('.login-form-content')).toBeInTheDocument();
    expect(screen.queryByText('GD6 本地配置控制台')).not.toBeInTheDocument();

    const logo = screen.getByRole('img', { name: 'ThinkLink' });
    expect(logo).toHaveAttribute('src', expect.stringContaining('tkl-logo-white'));

    const website = screen.getByRole('link', { name: /官方网站.*think-link\.net/i });
    expect(website).toHaveAttribute('href', 'https://think-link.net');
    expect(website).toHaveAttribute('target', '_blank');
    expect(website).toHaveAttribute('rel', 'noreferrer');

    const cloud = screen.getByRole('link', { name: /云平台.*thinklink\.manthink\.cn/i });
    expect(cloud).toHaveAttribute('href', 'https://thinklink.manthink.cn');
    expect(cloud).toHaveAttribute('target', '_blank');
    expect(cloud).toHaveAttribute('rel', 'noreferrer');

    fireEvent.error(logo);
    expect(container.querySelector('.thinklink-fallback')).toHaveTextContent('ThinkLink');
  });

  it('focuses the password field, validates it, and never exposes production demo credentials', async () => {
    const user = userEvent.setup();
    const api = createGatewayApiStub({ token: vi.fn(() => '') });

    const { container } = render(
      <Providers api={api}>
        <LoginHarness />
      </Providers>,
    );

    const password = await screen.findByLabelText('访问密码');
    expect(password).toHaveFocus();
    expect(screen.queryByText('wifi!0804')).not.toBeInTheDocument();
    expect(Array.from(container.querySelectorAll('.cap-icon svg[data-icon]')).map((icon) => icon.getAttribute('data-icon'))).toEqual([
      'server',
      'pulse',
      'shield',
    ]);
    expect(screen.queryByText(/^(01|02|03)$/)).not.toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: '登录' }));
    expect(screen.getByRole('alert')).toHaveTextContent('此项必填');
  });

  it('四语种登录能力只描述 GD6 本地网关实际功能', async () => {
    const excluded = /节点|物模型|规则引擎|通知组|多租户|角色|API\s*KEY|Docker|nodes?|device models?|rules?|notification groups?|tenants?|roles?|API keys?|ノード|デバイスモデル|ルール|通知グループ|テナント|ロール|API キー|nodos?|modelos de dispositivo|reglas?|grupos de avisos|inquilinos?|claves API/i;
    for (const language of LANGUAGES) {
      const copy = [
        catalogs[language]['login.capabilityAccess'], catalogs[language]['login.capabilityAccessDetail'],
        catalogs[language]['login.capabilityRules'], catalogs[language]['login.capabilityRulesDetail'],
        catalogs[language]['login.capabilitySecurity'], catalogs[language]['login.capabilitySecurityDetail'],
      ].join(' ');
      expect(copy).not.toMatch(excluded);
      expect(copy).toMatch(/LoRaWAN/i);
      expect(copy).toMatch(/OTA/i);
    }

    render(<Providers api={createGatewayApiStub({ token: vi.fn(() => '') })}><LoginHarness /></Providers>);
    expect((await screen.findAllByText(/LoRaWAN/)).length).toBeGreaterThan(0);
    expect(screen.getByText(/OTA/)).toBeInTheDocument();
    expect(screen.queryByText(excluded)).not.toBeInTheDocument();
  });

  it('四语种恢复提示统一使用 Recovery 实体按键名', () => {
    for (const language of LANGUAGES) {
      const message = catalogs[language]['login.resetMessage'];
      expect(message).toContain('Recovery');
      expect(message).not.toMatch(/\bRESET\b/);
    }
  });

  it('stores the returned token, validates the session, and becomes authenticated', async () => {
    const user = userEvent.setup();
    const setToken = vi.fn();
    const login = vi.fn(async () => ({ token: 'fresh-token', expires_in: 86_400 }));
    const authState = vi.fn(async () => ({ using_default: true }));
    const api = createGatewayApiStub({ token: vi.fn(() => ''), setToken, login, authState });

    render(
      <Providers api={api}>
        <LoginHarness />
      </Providers>,
    );

    await user.type(await screen.findByLabelText('访问密码'), 'device password');
    await user.click(screen.getByRole('button', { name: '登录' }));

    expect(await screen.findByText('authenticated')).toBeInTheDocument();
    expect(login).toHaveBeenCalledWith('device password');
    expect(setToken).toHaveBeenCalledWith('fresh-token');
    expect(authState).toHaveBeenCalledTimes(1);
  });

  it('preserves and returns the desired route after a successful login', async () => {
    window.location.hash = '#/wifi';
    const user = userEvent.setup();
    const api = createGatewayApiStub({
      token: vi.fn(() => ''),
      login: vi.fn(async () => ({ token: 'fresh-token', expires_in: 86_400 })),
      authState: vi.fn(async () => ({ using_default: false })),
    });

    render(
      <Providers api={api}>
        <DesiredRouteProbe />
      </Providers>,
    );

    await user.click(await screen.findByRole('button', { name: 'none' }));
    expect(await screen.findByRole('button', { name: 'wifi' })).toBeInTheDocument();
  });

  it('reports a rejected login and selects the password for correction', async () => {
    const user = userEvent.setup();
    const login = vi.fn(async () => {
      throw new Error('invalid password');
    });
    const api = createGatewayApiStub({ token: vi.fn(() => ''), login });

    render(
      <Providers api={api}>
        <LoginHarness />
      </Providers>,
    );

    const password = await screen.findByLabelText<HTMLInputElement>('访问密码');
    await user.type(password, 'wrong password');
    await user.click(screen.getByRole('button', { name: '登录' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('密码错误');
    expect(password.selectionStart).toBe(0);
    expect(password.selectionEnd).toBe(password.value.length);
  });

  it('uses localized primary copy and exposes unexpected login diagnostics separately', async () => {
    const user = userEvent.setup();
    const login = vi.fn(async () => { throw new Error('HTTP 503 from auth endpoint'); });
    const api = createGatewayApiStub({ token: vi.fn(() => ''), login });

    render(
      <Providers api={api}>
        <LoginHarness />
      </Providers>,
    );

    await user.type(await screen.findByLabelText('访问密码'), 'device password');
    await user.click(screen.getByRole('button', { name: '登录' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('登录失败，请重试。');
    expect(screen.getByText('技术详情')).toBeInTheDocument();
    expect(screen.getByText('HTTP 503 from auth endpoint')).toBeInTheDocument();
  });
});
