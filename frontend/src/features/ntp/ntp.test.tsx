import { cleanup, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { NtpConfig } from '../../api/types';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import { NtpPage } from './NtpPage';

const NTP_CONFIG: NtpConfig = {
  servers: ['ntp.aliyun.com', 'cn.pool.ntp.org', 'pool.ntp.org'],
  timezone: 'CST-8',
};

function Providers({ api, children }: { api: GatewayApi; children: ReactNode }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage="zh">
        <ToastProvider>{children}</ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

function createApi(config: NtpConfig = NTP_CONFIG) {
  return createGatewayApiStub({
    getNtp: vi.fn(async () => config),
    putNtp: vi.fn(async () => ({ applied: true })),
  });
}

describe('NtpPage', () => {
  afterEach(cleanup);

  beforeEach(() => {
    window.localStorage.clear();
  });

  it('显示已保存的服务器和可选时区', async () => {
    render(<Providers api={createApi()}><NtpPage /></Providers>);

    expect(await screen.findByLabelText('主服务器')).toHaveValue('ntp.aliyun.com');
    expect(screen.getByLabelText('备用服务器 1')).toHaveValue('cn.pool.ntp.org');
    expect(screen.getByLabelText('备用服务器 2')).toHaveValue('pool.ntp.org');
    expect(screen.getByLabelText('时区')).toHaveValue('CST-8');
    expect(screen.getByRole('option', { name: 'UTC+08:00' })).toBeInTheDocument();
  });

  it('拒绝非法主机名，并且不提交', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><NtpPage /></Providers>);

    const primary = await screen.findByLabelText('主服务器');
    await user.clear(primary);
    await user.type(primary, 'ntp.aliyun.com:123');
    await user.click(screen.getByRole('button', { name: '保存' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('请输入主机名或 IPv4 地址');
    expect(api.putNtp).not.toHaveBeenCalled();
  });

  it('清空备用服务器后只提交剩下的地址，并提示已重新对时', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><NtpPage /></Providers>);

    await user.clear(await screen.findByLabelText('备用服务器 1'));
    await user.clear(screen.getByLabelText('备用服务器 2'));
    await user.click(screen.getByRole('button', { name: '保存' }));

    expect(api.putNtp).toHaveBeenCalledWith({ servers: ['ntp.aliyun.com'], timezone: 'CST-8' });
    expect(await screen.findByText('时区已生效，正在使用保存的服务器重新对时。')).toBeInTheDocument();
  });

  it('保存新时区，并将重置目标更新为已保存值', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><NtpPage /></Providers>);

    const timezone = await screen.findByLabelText('时区');
    await user.selectOptions(timezone, 'UTC-5:30');
    await user.click(screen.getByRole('button', { name: '保存' }));
    expect(api.putNtp).toHaveBeenCalledWith({ servers: NTP_CONFIG.servers, timezone: 'UTC-5:30' });
    await screen.findByText('时间同步设置已保存');
    await user.selectOptions(timezone, 'UTC0');
    await user.click(screen.getByRole('button', { name: '重置' }));
    expect(timezone).toHaveValue('UTC-5:30');
  });

  it('重新打开时回显已保存时区，保存失败时重置恢复原值', async () => {
    const user = userEvent.setup();
    const api = createApi({ ...NTP_CONFIG, timezone: 'UTC5' });
    vi.mocked(api.putNtp).mockRejectedValue(new Error('write failed'));
    render(<Providers api={api}><NtpPage /></Providers>);

    const timezone = await screen.findByLabelText('时区');
    expect(timezone).toHaveValue('UTC5');
    await user.selectOptions(timezone, 'UTC0');
    await user.click(screen.getByRole('button', { name: '保存' }));
    await screen.findByText('时间同步设置保存失败');
    expect(timezone).toHaveValue('UTC0');
    await user.click(screen.getByRole('button', { name: '重置' }));
    expect(timezone).toHaveValue('UTC5');
  });

  it('大小写不同的重复地址不能保存', async () => {
    const user = userEvent.setup();
    const api = createApi();
    render(<Providers api={api}><NtpPage /></Providers>);

    const backup = await screen.findByLabelText('备用服务器 1');
    await user.clear(backup);
    await user.type(backup, 'NTP.Aliyun.com');
    await user.click(screen.getByRole('button', { name: '保存' }));

    expect(await screen.findAllByText('服务器地址不能重复')).toHaveLength(2);
    expect(api.putNtp).not.toHaveBeenCalled();
  });
});
