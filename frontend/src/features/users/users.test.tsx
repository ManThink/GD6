import { cleanup, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import type { Language } from '../../i18n/catalog';
import { UsersPage } from './UsersPage';

function Providers({ api, children, language = 'zh' }: { api: GatewayApi; children: ReactNode; language?: Language }) {
  return <ApiProvider api={api}><I18nProvider initialLanguage={language}><ToastProvider><DialogProvider>{children}</DialogProvider></ToastProvider></I18nProvider></ApiProvider>;
}

function renderPage(api: GatewayApi, language: Language = 'zh') {
  return render(<Providers api={api} language={language}><UsersPage /></Providers>);
}

describe('UsersPage', () => {
  afterEach(cleanup);

  it('在使用默认密码时显示安全警告', async () => {
    renderPage(createGatewayApiStub({ authState: vi.fn(async () => ({ using_default: true })) }));
    expect(await screen.findByText(/出厂默认密码/)).toBeInTheDocument();
  });

  it('不裁剪密码并在成功后清空三个字段', async () => {
    const user = userEvent.setup();
    const setPassword = vi.fn(async () => ({ ok: true }));
    renderPage(createGatewayApiStub({ authState: vi.fn(async () => ({ using_default: false })), setPassword }));
    const current = await screen.findByLabelText('当前密码');
    const next = screen.getByLabelText('新密码');
    const confirm = screen.getByLabelText('确认新密码');
    await user.type(current, ' old password ');
    await user.type(next, ' new password ');
    await user.type(confirm, ' new password ');
    await user.click(screen.getByRole('button', { name: '修改密码' }));

    await waitFor(() => expect(setPassword).toHaveBeenCalledWith(' old password ', ' new password '));
    await waitFor(() => {
      expect(current).toHaveValue('');
      expect(next).toHaveValue('');
      expect(confirm).toHaveValue('');
    });
  });

  it('保存忙碌期间阻止重复提交', async () => {
    const user = userEvent.setup();
    let resolveSave: (() => void) | undefined;
    const setPassword = vi.fn(() => new Promise<{ ok: true }>((resolve) => { resolveSave = () => resolve({ ok: true }); }));
    renderPage(createGatewayApiStub({ authState: vi.fn(async () => ({ using_default: false })), setPassword }));
    await user.type(await screen.findByLabelText('当前密码'), 'old-password');
    await user.type(screen.getByLabelText('新密码'), 'new-password');
    await user.type(screen.getByLabelText('确认新密码'), 'new-password');
    const submit = screen.getByRole('button', { name: '修改密码' });
    await user.click(submit);
    await user.click(submit);

    expect(setPassword).toHaveBeenCalledTimes(1);
    expect(submit).toBeDisabled();
    resolveSave?.();
    await waitFor(() => expect(submit).not.toBeDisabled());
  });

  it('修改默认密码成功后刷新安全状态并移除警告', async () => {
    const user = userEvent.setup();
    const authState = vi.fn(async () => ({ using_default: true }));
    renderPage(createGatewayApiStub({ authState, setPassword: vi.fn(async () => ({ ok: true })) }));
    expect(await screen.findByText(/出厂默认密码/)).toBeInTheDocument();
    await user.type(screen.getByLabelText('当前密码'), 'old-password');
    await user.type(screen.getByLabelText('新密码'), 'new-password');
    await user.type(screen.getByLabelText('确认新密码'), 'new-password');
    await user.click(screen.getByRole('button', { name: '修改密码' }));

    expect(await screen.findByText('已自定义')).toBeInTheDocument();
    expect(screen.queryByText(/当前仍在使用出厂默认密码/)).not.toBeInTheDocument();
    expect(authState).toHaveBeenCalledTimes(1);
  });

  it('四语种 catalog 提供本地化的鉴权方式值', async () => {
    renderPage(createGatewayApiStub({ authState: vi.fn(async () => ({ using_default: false })) }), 'ja');
    expect(await screen.findByText('パスワード + Bearer Token')).toBeInTheDocument();
    expect(screen.queryByText('Password + Bearer Token')).not.toBeInTheDocument();
  });
});
