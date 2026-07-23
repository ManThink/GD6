import { cleanup, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { EthernetConfig, EthernetUpdate } from '../../api/types';
import { AuthProvider } from '../../app/AuthProvider';
import { StatusProvider } from '../../app/StatusProvider';
import { createGatewayApiStub, STATUS_FIXTURE } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import type { Language } from '../../i18n/catalog';
import { I18nProvider } from '../../i18n/I18nProvider';
import { EthernetPage } from './EthernetPage';

const ETHERNET_CONFIG: EthernetConfig = {
  is_dhcp: true,
  static_ip: '192.168.1.50',
  static_netmask: '255.255.255.0',
  static_gateway: '192.168.1.1',
  static_dns_main: '223.5.5.5',
  static_dns_backup: '114.114.114.114',
  power_on: true,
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

function createApi(config: EthernetConfig = ETHERNET_CONFIG) {
  return createGatewayApiStub({
    token: vi.fn(() => 'valid-token'),
    authState: vi.fn(async () => ({ using_default: false })),
    status: vi.fn(async () => STATUS_FIXTURE),
    getEthernet: vi.fn(async () => config),
    putEthernet: vi.fn(async () => ({ applied: true, reboot_required: true })),
    ethernetPower: vi.fn(async (action) => ({ power_on: action !== 'off' })),
  });
}

describe('EthernetPage', () => {
  afterEach(cleanup);

  beforeEach(() => {
    window.localStorage.clear();
    window.location.hash = '#/ethernet';
  });

  it('DHCP 模式隐藏静态输入，并显示共享状态中的实际分配值', async () => {
    const api = createApi();
    render(<Providers api={api}><EthernetPage /></Providers>);

    expect(await screen.findByRole('button', { name: /自动获取/ })).toHaveAttribute('aria-pressed', 'true');
    expect(screen.queryByLabelText('IP 地址')).not.toBeInTheDocument();
    expect((await screen.findAllByText('192.168.1.210')).length).toBeGreaterThan(0);
    expect(screen.getAllByText('255.255.255.0').length).toBeGreaterThan(0);
    expect(screen.getAllByText('192.168.1.254').length).toBeGreaterThan(0);
    expect(api.status).toHaveBeenCalledTimes(1);
  });

  it('共享状态首次失败时显示本地化错误和技术详情，并可重试恢复', async () => {
    const user = userEvent.setup();
    const api = createApi();
    api.status = vi
      .fn()
      .mockRejectedValueOnce(new Error('status transport offline'))
      .mockResolvedValueOnce(STATUS_FIXTURE);
    render(<Providers api={api}><EthernetPage /></Providers>);

    const heading = await screen.findByRole('heading', { name: '加载失败' });
    const alert = heading.closest('[role="alert"]');
    expect(alert).not.toBeNull();
    expect(within(alert as HTMLElement).getByText('status transport offline')).toBeInTheDocument();
    expect(screen.queryByText('断开')).not.toBeInTheDocument();

    await user.click(within(alert as HTMLElement).getByRole('button', { name: '重试' }));
    expect((await screen.findAllByText('192.168.1.210')).length).toBeGreaterThan(0);
    expect(api.status).toHaveBeenCalledTimes(2);
  });

  it('共享状态缺少 Ethernet 数据时显示未知而不是断开', async () => {
    const api = createApi();
    api.status = vi.fn(async () => ({ ...STATUS_FIXTURE, ethernet: undefined as never }));
    render(<Providers api={api}><EthernetPage /></Providers>);

    expect((await screen.findAllByText('未知')).length).toBeGreaterThan(0);
    expect(screen.queryByText('断开')).not.toBeInTheDocument();
  });

  it('静态模式先完整校验，IP 变化确认后只提交固定七字段', async () => {
    const user = userEvent.setup();
    const api = createApi({ ...ETHERNET_CONFIG, is_dhcp: false });
    render(<Providers api={api}><EthernetPage /></Providers>);

    const ip = await screen.findByLabelText('IP 地址');
    await user.clear(ip);
    await user.type(ip, '192.168.2.50');
    await user.clear(screen.getByLabelText('子网掩码'));
    await user.type(screen.getByLabelText('子网掩码'), '255.0.255.0');
    await user.click(screen.getByRole('button', { name: '保存' }));

    expect(await screen.findByText('子网掩码必须是连续掩码')).toBeInTheDocument();
    expect(api.putEthernet).not.toHaveBeenCalled();

    await user.clear(screen.getByLabelText('子网掩码'));
    await user.type(screen.getByLabelText('子网掩码'), '255.255.255.0');
    await user.clear(screen.getByLabelText('默认网关'));
    await user.type(screen.getByLabelText('默认网关'), '192.168.2.1');
    await user.click(screen.getByRole('button', { name: '保存' }));

    const dialog = await screen.findByRole('dialog', { name: '保存静态 IP 配置？' });
    expect(dialog).toHaveTextContent('192.168.2.50');
    expect(api.putEthernet).not.toHaveBeenCalled();
    await user.click(within(dialog).getByRole('button', { name: '确认保存' }));

    await waitFor(() => expect(api.putEthernet).toHaveBeenCalledOnce());
    const payload = vi.mocked(api.putEthernet).mock.calls[0]?.[0];
    expect(payload).toEqual({
      is_dhcp: false,
      static_ip: '192.168.2.50',
      static_netmask: '255.255.255.0',
      static_gateway: '192.168.2.1',
      static_dns_main: '223.5.5.5',
      static_dns_backup: '114.114.114.114',
      power_on: true,
    });
    expect(Object.keys(payload ?? {})).toHaveLength(7);
    expect(api.ethernetPower).not.toHaveBeenCalled();
  });

  it('保存断电状态时只发送一次 PUT 且不预调用电源接口', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><EthernetPage /></Providers>);

    await user.click(await screen.findByRole('checkbox', { name: /有线网口供电/ }));
    await user.click(screen.getByRole('button', { name: '保存' }));
    const dialog = await screen.findByRole('dialog', { name: '保存将断开有线网口供电？' });
    await user.click(within(dialog).getByRole('button', { name: '确认断电并保存' }));

    await waitFor(() => expect(api.putEthernet).toHaveBeenCalledOnce());
    expect(api.putEthernet).toHaveBeenCalledWith({ is_dhcp: true, power_on: false });
    expect(api.ethernetPower).not.toHaveBeenCalled();
  });

  it('保存进行中锁定全部可变控件，完成后保留提交时的静态配置', async () => {
    const user = userEvent.setup();
    let resolveSave: (() => void) | undefined;
    const putEthernet = vi.fn((_body: EthernetUpdate) => new Promise<{ applied: true; reboot_required: true }>((resolve) => {
      resolveSave = () => resolve({ applied: true, reboot_required: true });
    }));
    const api = createApi({ ...ETHERNET_CONFIG, is_dhcp: false });
    api.putEthernet = putEthernet;
    render(<Providers api={api}><EthernetPage /></Providers>);

    const backupDns = await screen.findByLabelText('备用 DNS');
    await user.clear(backupDns);
    await user.type(backupDns, '8.8.8.8');
    await user.click(screen.getByRole('button', { name: '保存' }));
    await waitFor(() => expect(putEthernet).toHaveBeenCalledOnce());

    expect(screen.getByRole('checkbox', { name: /有线网口供电/ })).toBeDisabled();
    expect(screen.getByRole('button', { name: /自动获取/ })).toBeDisabled();
    expect(screen.getByRole('button', { name: /手动设置/ })).toBeDisabled();
    expect(screen.getByLabelText('IP 地址')).toBeDisabled();
    expect(backupDns).toBeDisabled();
    expect(screen.getByRole('button', { name: '重新上电' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '断电' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重置' })).toBeDisabled();
    await user.type(backupDns, '9');
    expect(backupDns).toHaveValue('8.8.8.8');

    resolveSave?.();
    await waitFor(() => expect(screen.getByRole('button', { name: '保存' })).not.toBeDisabled());
    expect(screen.getByLabelText('备用 DNS')).toHaveValue('8.8.8.8');
    expect(putEthernet.mock.calls[0]?.[0]).toMatchObject({ static_dns_backup: '8.8.8.8' });
  });

  it('在西班牙语界面本地化显示当前静态获取方式', async () => {
    const api = createApi({ ...ETHERNET_CONFIG, is_dhcp: false });
    api.status = vi.fn(async () => ({
      ...STATUS_FIXTURE,
      ethernet: { ...STATUS_FIXTURE.ethernet, is_dhcp: false },
    }));
    render(<Providers api={api} language="es"><EthernetPage /></Providers>);

    expect(await screen.findByText('Estática manual')).toBeInTheDocument();
    expect(screen.queryByText(/^Static$/)).not.toBeInTheDocument();
  });

  it('断电操作在确认前不调用电源 API', async () => {
    const user = userEvent.setup();
    const api = createApi();
    api.ethernetPower = vi.fn(async () => ({ power_on: true }));
    render(<Providers api={api}><EthernetPage /></Providers>);

    await user.click(await screen.findByRole('button', { name: '断电' }));
    const dialog = screen.getByRole('dialog', { name: '断开有线网口供电？' });
    expect(dialog).toHaveTextContent('页面会失联');
    expect(api.ethernetPower).not.toHaveBeenCalled();
    await user.click(within(dialog).getByRole('button', { name: '确认断电' }));
    await waitFor(() => expect(api.ethernetPower).toHaveBeenCalledWith('off'));
    expect(screen.getByRole('checkbox', { name: /有线网口供电/ })).not.toBeChecked();
  });

  it('重新上电也说明链路影响，且不改变持久化开关', async () => {
    const user = userEvent.setup();
    const api = createApi({ ...ETHERNET_CONFIG, power_on: false });
    render(<Providers api={api}><EthernetPage /></Providers>);

    await user.click(await screen.findByRole('button', { name: '重新上电' }));
    const dialog = screen.getByRole('dialog', { name: '重新上电有线网口？' });
    expect(dialog).toHaveTextContent('链路中断');
    expect(api.ethernetPower).not.toHaveBeenCalled();
    await user.click(within(dialog).getByRole('button', { name: '确认重新上电' }));
    await waitFor(() => expect(api.ethernetPower).toHaveBeenCalledWith('cycle'));
    expect(screen.getByRole('checkbox', { name: /有线网口供电/ })).not.toBeChecked();
  });

  it('电源 API 失败时显示本地化主提示，并把原始错误保留为次级详情', async () => {
    const user = userEvent.setup();
    const api = createApi();
    api.ethernetPower = vi.fn(async () => { throw new Error('relay bus offline'); });
    render(<Providers api={api}><EthernetPage /></Providers>);

    await user.click(await screen.findByRole('button', { name: '断电' }));
    const dialog = screen.getByRole('dialog', { name: '断开有线网口供电？' });
    await user.click(within(dialog).getByRole('button', { name: '确认断电' }));

    const localized = await screen.findByText('有线网口电源操作失败');
    const toast = localized.closest('.toast');
    expect(toast).not.toBeNull();
    expect(within(toast as HTMLElement).getByText(/relay bus offline/)).toBeInTheDocument();
  });

  it('卸载时中止尚未完成的配置请求', async () => {
    let requestSignal: AbortSignal | undefined;
    const api = createApi();
    api.getEthernet = vi.fn((signal?: AbortSignal) => {
      requestSignal = signal;
      return new Promise<EthernetConfig>(() => undefined);
    });
    const view = render(<Providers api={api}><EthernetPage /></Providers>);

    await waitFor(() => expect(api.getEthernet).toHaveBeenCalledOnce());
    view.unmount();
    expect(requestSignal?.aborted).toBe(true);
  });
});
