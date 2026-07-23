import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { RemoteConfig, RemoteStatus, RemoteUpdate } from '../../api/types';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import type { Language } from '../../i18n/catalog';
import { RemotePage } from './RemotePage';

const CONFIG: RemoteConfig = {
  enabled: true,
  broker_uri: 'mqtts://broker.example:8883',
  client_id: 'gd6-demo',
  username: 'gateway',
  password_set: true,
  qos: 1,
  keepalive: 60,
  clean_session: true,
  topic_req: 'gd6/request',
  topic_resp: 'gd6/response',
  tls: { use_bundle: false, client_auth: false, ca_present: true, cert_present: true, key_present: true },
};

const STATUS: RemoteStatus = {
  enabled: true,
  broker_connected: true,
  broker_uri: CONFIG.broker_uri,
  last_disconnect_reason: '',
  uptime_s: 12,
  rx_request_count: 2,
  tx_response_count: 1,
  auth_fail_count: 0,
  last_request_ms: 10,
  last_op: 'get_status',
};

function Providers({ api, children, language = 'zh' }: { api: GatewayApi; children: ReactNode; language?: Language }) {
  return <ApiProvider api={api}><I18nProvider initialLanguage={language}><ToastProvider><DialogProvider>{children}</DialogProvider></ToastProvider></I18nProvider></ApiProvider>;
}

function apiForRemote(overrides: Partial<GatewayApi> = {}) {
  return createGatewayApiStub({
    getRemote: vi.fn(async () => CONFIG),
    putRemote: vi.fn(async () => ({ applied: true })),
    remoteStatus: vi.fn(async () => STATUS),
    remoteCertPut: vi.fn(async () => ({ uploaded: true })),
    remoteCertDelete: vi.fn(async () => ({ deleted: true })),
    authState: vi.fn(async () => ({ using_default: false })),
    ...overrides,
  });
}

function renderPage(api: GatewayApi, language: Language = 'zh') {
  return render(<Providers api={api} language={language}><RemotePage /></Providers>);
}

describe('RemotePage', () => {
  afterEach(() => { cleanup(); vi.useRealTimers(); });

  it('编辑顶行三个开关、Broker、Topic、QoS 与 Keepalive，且空密码不进入 DTO', async () => {
    const user = userEvent.setup();
    const putRemote = vi.fn(async (_body: RemoteUpdate) => ({ applied: true }));
    renderPage(apiForRemote({ putRemote }));
    const enabled = await screen.findByRole('checkbox', { name: '启用远程配置通道' });
    const clean = screen.getByRole('checkbox', { name: '清除会话' });
    const bundle = screen.getByRole('checkbox', { name: '使用内置 CA 包' });
    expect(enabled).toBeChecked();
    expect(clean).toBeChecked();
    expect(bundle).not.toBeChecked();
    const broker = screen.getByLabelText('Broker 地址');
    await user.clear(broker);
    await user.type(broker, 'mqtts://new.example:8883');
    await user.clear(screen.getByLabelText('请求主题'));
    await user.type(screen.getByLabelText('请求主题'), 'new/request');
    await user.selectOptions(screen.getByLabelText('QoS'), '0');
    await user.clear(screen.getByLabelText('Keepalive (s)'));
    await user.type(screen.getByLabelText('Keepalive (s)'), '90');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));

    await waitFor(() => expect(putRemote).toHaveBeenCalledOnce());
    expect(putRemote.mock.calls[0]?.[0]).toMatchObject({ broker_uri: 'mqtts://new.example:8883', topic_req: 'new/request', qos: 0, keepalive: 90 });
    expect(putRemote.mock.calls[0]?.[0]).not.toHaveProperty('password');
    expect(putRemote.mock.calls[0]?.[0]).not.toHaveProperty('password_set');
    expect(putRemote.mock.calls[0]?.[0].tls).toEqual({ use_bundle: false, client_auth: false });
    expect(putRemote.mock.calls[0]?.[0].tls).not.toHaveProperty('ca_present');
  });

  it('仅在密码非空时发送原始密码值', async () => {
    const user = userEvent.setup();
    const putRemote = vi.fn(async (_body: RemoteUpdate) => ({ applied: true }));
    renderPage(apiForRemote({ putRemote }));
    await user.type(await screen.findByLabelText('密码'), ' remote secret ');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(putRemote).toHaveBeenCalledOnce());
    expect(putRemote.mock.calls[0]?.[0]).toMatchObject({ password: ' remote secret ' });
  });

  it('初始未配置密码时，保存非空新密码后清空输入并显示保留现有密码提示', async () => {
    const user = userEvent.setup();
    const putRemote = vi.fn(async (_body: RemoteUpdate) => ({ applied: true }));
    renderPage(apiForRemote({
      getRemote: vi.fn(async () => ({ ...CONFIG, password_set: false })),
      putRemote,
    }));

    const password = await screen.findByLabelText<HTMLInputElement>('密码');
    expect(password).not.toHaveAttribute('placeholder');
    await user.type(password, 'new remote secret');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));

    await waitFor(() => expect(putRemote).toHaveBeenCalledOnce());
    expect(password).toHaveValue('');
    expect(password).toHaveAttribute('placeholder', '已配置，留空保留原值');
  });

  it('根据 TLS 开关条件显示证书，并通过 remote API 上传且限制为 16 KiB', async () => {
    const user = userEvent.setup();
    const remoteCertPut = vi.fn(async () => ({ uploaded: true }));
    renderPage(apiForRemote({ remoteCertPut }));
    expect(await screen.findByRole('group', { name: 'CA 证书' })).toBeInTheDocument();
    expect(screen.queryByRole('group', { name: '客户端证书' })).not.toBeInTheDocument();
    await user.click(screen.getByRole('checkbox', { name: '启用双向认证' }));
    const clientCertificate = screen.getByRole('group', { name: '客户端证书' });
    const input = within(clientCertificate).getByTestId('upload-input');
    const tooLarge = new File([new Uint8Array(16 * 1024 + 1)], 'large.pem', { type: 'text/plain' });
    await user.upload(input, tooLarge);
    expect(remoteCertPut).not.toHaveBeenCalled();
    expect(await screen.findByText(/16 KiB/)).toBeInTheDocument();
    await user.upload(input, new File(['certificate'], 'client.pem', { type: 'text/plain' }));
    await waitFor(() => expect(remoteCertPut).toHaveBeenCalledWith('cert', expect.any(ArrayBuffer)));
  });

  it('删除证书前确认并调用 remote 删除 API', async () => {
    const user = userEvent.setup();
    const remoteCertDelete = vi.fn(async () => ({ deleted: true }));
    renderPage(apiForRemote({ remoteCertDelete }));
    const ca = await screen.findByRole('group', { name: 'CA 证书' });
    await user.click(within(ca).getByRole('button', { name: '删除' }));
    expect(screen.getByRole('dialog')).toBeInTheDocument();
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: '删除' }));
    await waitFor(() => expect(remoteCertDelete).toHaveBeenCalledWith('ca'));
  });

  it('每五秒轮询一次状态', async () => {
    vi.useFakeTimers();
    const remoteStatus = vi.fn(async () => STATUS);
    renderPage(apiForRemote({ remoteStatus }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(remoteStatus).toHaveBeenCalledTimes(1);
    await act(async () => vi.advanceTimersByTimeAsync(5_000));
    expect(remoteStatus).toHaveBeenCalledTimes(2);
  });

  it('呈现配置加载、错误与空状态以及状态成功内容', async () => {
    let resolveConfig: ((config: RemoteConfig) => void) | undefined;
    const pending = apiForRemote({ getRemote: vi.fn(() => new Promise<RemoteConfig>((resolve) => { resolveConfig = resolve; })) });
    const view = renderPage(pending);
    expect(screen.getByRole('status')).toHaveTextContent(/加载/);
    await act(async () => { resolveConfig?.(CONFIG); });
    expect(await screen.findByText('get_status')).toBeInTheDocument();
    view.unmount();

    renderPage(apiForRemote({ getRemote: vi.fn(async () => { throw new Error('配置不可用'); }) }));
    expect(await screen.findByRole('alert')).toHaveTextContent('配置不可用');
    cleanup();

    renderPage(apiForRemote({ remoteStatus: vi.fn(async () => ({ ...STATUS, enabled: false })) }));
    expect(await screen.findByText('远程配置通道未启用')).toBeInTheDocument();
  });

  it('保存期间禁用表单，避免重复提交', async () => {
    const user = userEvent.setup();
    let resolveSave: (() => void) | undefined;
    const putRemote = vi.fn(() => new Promise<{ applied: true }>((resolve) => { resolveSave = () => resolve({ applied: true }); }));
    renderPage(apiForRemote({ putRemote }));
    const submit = await screen.findByRole('button', { name: '保存并应用' });
    await user.click(submit);
    await user.click(submit);
    expect(putRemote).toHaveBeenCalledTimes(1);
    expect(submit).toBeDisabled();
    expect(screen.getByLabelText('Broker 地址')).toBeDisabled();
    resolveSave?.();
    await waitFor(() => expect(submit).not.toBeDisabled());
  });

  it('authState 等待期间同步锁定一次提交、禁用表单并使用入口快照', async () => {
    let resolveAuth: ((value: { using_default: boolean }) => void) | undefined;
    const authState = vi.fn(() => new Promise<{ using_default: boolean }>((resolve) => { resolveAuth = resolve; }));
    const putRemote = vi.fn(async (_body: RemoteUpdate) => ({ applied: true }));
    const view = renderPage(apiForRemote({ authState, putRemote }));
    const submit = await screen.findByRole('button', { name: '保存并应用' });
    const broker = screen.getByLabelText('Broker 地址');
    const form = view.container.querySelector('form');
    expect(form).not.toBeNull();

    fireEvent.submit(form as HTMLFormElement);
    fireEvent.submit(form as HTMLFormElement);
    expect(authState).toHaveBeenCalledTimes(1);
    expect(submit).toBeDisabled();
    expect(broker).toBeDisabled();
    fireEvent.change(broker, { target: { value: 'mqtts://late-change.example:8883' } });
    resolveAuth?.({ using_default: false });

    await waitFor(() => expect(putRemote).toHaveBeenCalledOnce());
    expect(putRemote.mock.calls[0]?.[0]).toMatchObject({ broker_uri: CONFIG.broker_uri });
  });

  it('默认密码确认期间保持锁定，取消后释放并允许重新提交', async () => {
    const user = userEvent.setup();
    const authState = vi.fn(async () => ({ using_default: true }));
    const putRemote = vi.fn(async () => ({ applied: true }));
    const view = renderPage(apiForRemote({ authState, putRemote }));
    const submit = await screen.findByRole('button', { name: '保存并应用' });
    const form = view.container.querySelector('form') as HTMLFormElement;
    fireEvent.submit(form);
    expect(await screen.findByRole('dialog')).toBeInTheDocument();
    fireEvent.submit(form);
    expect(authState).toHaveBeenCalledTimes(1);
    expect(submit).toBeDisabled();

    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: '取消' }));
    await waitFor(() => expect(submit).not.toBeDisabled());
    fireEvent.submit(form);
    await waitFor(() => expect(authState).toHaveBeenCalledTimes(2));
    expect(putRemote).not.toHaveBeenCalled();
  });

  it('authState 失败时关闭保存流程并显示本地化错误', async () => {
    const putRemote = vi.fn(async (_body: RemoteUpdate) => ({ applied: true }));
    renderPage(apiForRemote({ authState: vi.fn(async () => { throw new Error('auth unavailable'); }), putRemote }));
    await userEvent.click(await screen.findByRole('button', { name: '保存并应用' }));
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('无法确认密码安全状态');
    expect(alert).toHaveTextContent('auth unavailable');
    expect(putRemote).not.toHaveBeenCalled();
  });

  it.each(['90abc', '0', '-1', '3601'])('拒绝无效 Keepalive：%s', async (value) => {
    const user = userEvent.setup();
    const putRemote = vi.fn(async (_body: RemoteUpdate) => ({ applied: true }));
    renderPage(apiForRemote({ putRemote }));
    const keepalive = await screen.findByLabelText('Keepalive (s)');
    expect(keepalive).toHaveAttribute('min', '5');
    expect(keepalive).toHaveAttribute('max', '3600');
    await user.clear(keepalive);
    await user.type(keepalive, value);
    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    expect(await screen.findByText('Keepalive 必须是 5 到 3600 之间的整数')).toBeInTheDocument();
    expect(putRemote).not.toHaveBeenCalled();
  });

  it('remoteStatus 拒绝时呈现状态错误及原始详情', async () => {
    renderPage(apiForRemote({ remoteStatus: vi.fn(async () => { throw new Error('status unavailable'); }) }));
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('状态读取失败');
    expect(alert).toHaveTextContent('status unavailable');
  });

  it('卸载时中止当前状态请求并停止后续轮询', async () => {
    vi.useFakeTimers();
    let signal: AbortSignal | undefined;
    const remoteStatus = vi.fn((nextSignal?: AbortSignal) => {
      signal = nextSignal;
      return new Promise<RemoteStatus>(() => undefined);
    });
    const view = renderPage(apiForRemote({ remoteStatus }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(remoteStatus).toHaveBeenCalledOnce();
    view.unmount();
    expect(signal?.aborted).toBe(true);
    await act(async () => vi.advanceTimersByTimeAsync(10_000));
    expect(remoteStatus).toHaveBeenCalledOnce();
  });

  it('四语种 catalog 提供本地化的 Clean Session 文案', async () => {
    renderPage(apiForRemote(), 'ja');
    expect(await screen.findByRole('checkbox', { name: 'クリーンセッション' })).toBeInTheDocument();
  });
});
