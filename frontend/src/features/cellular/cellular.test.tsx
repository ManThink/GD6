import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { CellularConfig, CellularStatus, CellularUpdate } from '../../api/types';
import { CELLULAR_FIXTURE, createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import { CellularPage } from './CellularPage';

const CELLULAR_CONFIG: CellularConfig = {
  enabled: true,
  apn: 'cmnet',
  username: '',
  password_set: true,
  pin_set: true,
  priority: 'backup',
};

function Providers({ api, children }: { api: GatewayApi; children: ReactNode }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage="zh">
        <ToastProvider>
          <DialogProvider>{children}</DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

function apiForCellular(overrides: Partial<GatewayApi> = {}): GatewayApi {
  return createGatewayApiStub({
    getCellular: vi.fn(async () => CELLULAR_CONFIG),
    putCellular: vi.fn(async () => ({ applied: true })),
    cellularStatus: vi.fn(async () => CELLULAR_FIXTURE),
    ...overrides,
  });
}

describe('CellularPage', () => {
  afterEach(() => {
    cleanup();
    vi.useRealTimers();
  });

  beforeEach(() => {
    window.localStorage.clear();
    window.location.hash = '#/cellular';
  });

  it('首行只保留启用与主用开关，不显示串口波特率', async () => {
    const api = apiForCellular();
    const { container } = render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    expect(await screen.findByRole('heading', { name: '蜂窝 Cellular' })).toBeInTheDocument();
    const firstRow = container.querySelector('.cellular-primary-row');
    expect(firstRow).not.toBeNull();
    expect(within(firstRow as HTMLElement).getAllByRole('checkbox')).toHaveLength(2);
    expect(within(firstRow as HTMLElement).getByRole('checkbox', { name: '启用 4G 模块' })).toBeChecked();
    expect(within(firstRow as HTMLElement).getByRole('checkbox', { name: '4G 作为主用链路' })).not.toBeChecked();
    expect(screen.queryByLabelText('串口波特率')).not.toBeInTheDocument();
  });

  it.each([
    [{ ...CELLULAR_FIXTURE, modem_present: false }, '未检测到 4G 模块。请确认模块已供电、UART 接线正确。'],
    [{ ...CELLULAR_FIXTURE, sim_state: 'absent' as const }, '模块在线，但未检测到 SIM 卡。'],
  ])('renders absent modem or SIM as an empty state', async (status, message) => {
    const api = apiForCellular({ cellularStatus: vi.fn(async () => status) });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    expect(await screen.findByRole('status', { name: '模块状态空状态' })).toHaveTextContent(message);
  });

  it('localizes modem enums instead of exposing raw backend values', async () => {
    const api = apiForCellular();
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    expect(await screen.findByText('SIM 卡就绪')).toBeInTheDocument();
    expect(screen.getByText('已注册到本地网络')).toBeInTheDocument();
    expect(screen.queryByText('ready')).not.toBeInTheDocument();
    expect(screen.queryByText('home')).not.toBeInTheDocument();
  });

  it('使用批准的蜂窝状态摘要结构', async () => {
    const api = apiForCellular();
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    const pppStatus = await screen.findByText('PPP 已拨号');
    const summary = pppStatus.closest('.cellular-status-summary');
    expect(summary).not.toBeNull();
    expect(summary?.querySelectorAll('.status-pill')).toHaveLength(3);
    expect(within(summary as HTMLElement).getByText(/dBm · CSQ/)).toBeInTheDocument();
  });

  it('把 unknown 接入制式映射为公共未知文案', async () => {
    const api = apiForCellular({
      cellularStatus: vi.fn(async () => ({ ...CELLULAR_FIXTURE, access_tech: 'unknown' as const })),
    });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    expect(await screen.findByText('未知')).toBeInTheDocument();
    expect(screen.queryByText('unknown')).not.toBeInTheDocument();
  });

  it('仅在启用蜂窝网络时把 APN 标记为必填', async () => {
    const user = userEvent.setup();
    const putCellular = vi.fn(async (_body: CellularUpdate) => ({ applied: true }));
    const api = apiForCellular({
      getCellular: vi.fn(async () => ({ ...CELLULAR_CONFIG, enabled: false, apn: '' })),
      putCellular,
    });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    const apn = await screen.findByLabelText('APN');
    expect(apn).not.toHaveAttribute('aria-required');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(putCellular).toHaveBeenCalledOnce());
  });

  it('never submits password/PIN placeholders or response-only secret flags', async () => {
    const user = userEvent.setup();
    const putCellular = vi.fn(async (_body: CellularUpdate) => ({ applied: true }));
    const api = apiForCellular({ putCellular });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    const password = await screen.findByLabelText('密码');
    const pin = screen.getByLabelText('SIM PIN');
    expect(password).toHaveValue('');
    expect(password).toHaveAttribute('placeholder', '已配置，留空保留原值');
    expect(pin).toHaveValue('');
    expect(pin).toHaveAttribute('placeholder', '已配置，留空保留原值');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));

    await waitFor(() => expect(putCellular).toHaveBeenCalledTimes(1));
    expect(putCellular).toHaveBeenCalledWith({
      enabled: true,
      apn: 'cmnet',
      username: '',
      priority: 'backup',
    });
    const body = putCellular.mock.calls[0]?.[0];
    expect(body).not.toHaveProperty('baudrate');
    expect(body).not.toHaveProperty('password');
    expect(body).not.toHaveProperty('pin');
    expect(body).not.toHaveProperty('password_set');
    expect(body).not.toHaveProperty('pin_set');
  });

  it('submits only non-empty password and PIN values', async () => {
    const user = userEvent.setup();
    const putCellular = vi.fn(async (_body: CellularUpdate) => ({ applied: true }));
    const api = apiForCellular({ putCellular });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    await user.type(await screen.findByLabelText('密码'), 'carrier-secret');
    await user.type(screen.getByLabelText('SIM PIN'), '1234');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));

    await waitFor(() => expect(putCellular).toHaveBeenCalledTimes(1));
    expect(putCellular.mock.calls[0]?.[0]).toMatchObject({ password: 'carrier-secret', pin: '1234' });
  });

  it('保存进行中锁定全部配置控件，完成后保留提交时的拨号配置', async () => {
    const user = userEvent.setup();
    let resolveSave: (() => void) | undefined;
    const putCellular = vi.fn((_body: CellularUpdate) => new Promise<{ applied: true }>((resolve) => {
      resolveSave = () => resolve({ applied: true });
    }));
    const api = apiForCellular({ putCellular });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    const apn = await screen.findByLabelText('APN');
    await user.clear(apn);
    await user.type(apn, 'internet');
    await user.type(screen.getByLabelText('密码'), 'carrier-secret');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(putCellular).toHaveBeenCalledOnce());

    expect(screen.getByRole('checkbox', { name: '启用 4G 模块' })).toBeDisabled();
    expect(screen.getByRole('checkbox', { name: '4G 作为主用链路' })).toBeDisabled();
    expect(apn).toBeDisabled();
    expect(screen.getByLabelText('用户名')).toBeDisabled();
    expect(screen.getByLabelText('密码')).toBeDisabled();
    expect(screen.getByLabelText('SIM PIN')).toBeDisabled();
    expect(screen.getByRole('button', { name: '重置' })).toBeDisabled();
    await user.type(apn, '-late');
    expect(apn).toHaveValue('internet');

    resolveSave?.();
    await waitFor(() => expect(screen.getByRole('button', { name: '保存并应用' })).not.toBeDisabled());
    expect(screen.getByLabelText('APN')).toHaveValue('internet');
    expect(screen.getByLabelText('密码')).toHaveValue('');
    expect(putCellular.mock.calls[0]?.[0]).toMatchObject({ apn: 'internet', password: 'carrier-secret' });
  });

  it('uses localized status failure copy and keeps raw details secondary', async () => {
    const api = apiForCellular({ cellularStatus: vi.fn(async () => { throw new Error('AT+CEREG failed'); }) });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    const alert = await screen.findByRole('alert');
    expect(within(alert).getByRole('heading', { name: '模块状态读取失败' })).toBeInTheDocument();
    expect(within(alert).getByText('AT+CEREG failed')).toBeInTheDocument();
  });

  it('单次状态请求超时后可手动重试，且旧请求中止并不能发布过期结果', async () => {
    vi.useFakeTimers();
    let firstSignal: AbortSignal | undefined;
    let resolveFirst: ((value: CellularStatus) => void) | undefined;
    const cellularStatus = vi
      .fn()
      .mockImplementationOnce((signal?: AbortSignal) => {
        firstSignal = signal;
        return new Promise<CellularStatus>((resolve) => { resolveFirst = resolve; });
      })
      .mockResolvedValueOnce({ ...CELLULAR_FIXTURE, operator: 'Fresh Carrier' });
    const api = apiForCellular({ cellularStatus });
    render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(cellularStatus).toHaveBeenCalledOnce();
    await act(async () => vi.advanceTimersByTimeAsync(4_000));

    expect(screen.getByRole('heading', { name: '请求超时' })).toBeInTheDocument();
    expect(firstSignal?.aborted).toBe(true);
    fireEvent.click(screen.getByRole('button', { name: '重试模块状态' }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(screen.getByText('Fresh Carrier')).toBeInTheDocument();

    await act(async () => {
      resolveFirst?.({ ...CELLULAR_FIXTURE, operator: 'Stale Carrier' });
      await Promise.resolve();
    });
    expect(screen.queryByText('Stale Carrier')).not.toBeInTheDocument();
    expect(screen.getByText('Fresh Carrier')).toBeInTheDocument();
  });

  it('stops status polling and aborts the active request after unmount', async () => {
    vi.useFakeTimers();
    let statusSignal: AbortSignal | undefined;
    const cellularStatus = vi.fn((signal?: AbortSignal) => {
      statusSignal = signal;
      return new Promise<CellularStatus>(() => undefined);
    });
    const api = apiForCellular({ cellularStatus });
    const view = render(
      <Providers api={api}>
        <CellularPage />
      </Providers>,
    );

    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(cellularStatus).toHaveBeenCalledTimes(1);
    view.unmount();
    expect(statusSignal?.aborted).toBe(true);
    await act(async () => vi.advanceTimersByTimeAsync(15_000));
    expect(cellularStatus).toHaveBeenCalledTimes(1);
  });
});
