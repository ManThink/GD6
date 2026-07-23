import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { LoraConfig, LoraUpdate } from '../../api/types';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import type { Language } from '../../i18n/catalog';
import { I18nProvider } from '../../i18n/I18nProvider';
import { RadioPage } from './RadioPage';

const LORA_CONFIG: LoraConfig = {
  gateway_id: '5a53012a00000288',
  server_address: 'thinklink.manthink.cn',
  region: 'AS923',
  serv_port_up: 1_770,
  serv_port_down: 1_770,
  keepalive_interval: 10,
  stat_interval: 30,
  push_timeout_ms: 100,
  beacon_period: 0,
  beacon_freq_hz: 869_525_000,
  beacon_datarate: 9,
  beacon_bw_hz: 125_000,
  beacon_power: 14,
  beacon_infodesc: 0,
  chan_Lora_std: {
    enable: true,
    radio: 1,
    if: -200_000,
    bandwidth: 250_000,
    spread_factor: 7,
  },
  chan_freqs: [922_000_000, 922_200_000, 922_400_000, 922_600_000, 922_800_000, 923_000_000, 923_200_000, 923_400_000],
  chan_radios: [0, 0, 0, 0, 1, 1, 1, 1],
  uplink_driver: 'pktfwd',
};

function Providers({ api, children, language = 'zh' }: { api: GatewayApi; children: ReactNode; language?: Language }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage={language}>
        <ToastProvider>
          <DialogProvider>{children}</DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

function createApi(config: LoraConfig = LORA_CONFIG): GatewayApi {
  return createGatewayApiStub({
    getLora: vi.fn(async () => config),
    putLora: vi.fn(async () => ({ applied: true, restart_scheduled: true })),
    restart: vi.fn(async () => ({ restarted: true })),
  });
}

function renderPage(api: GatewayApi, language: Language = 'zh') {
  return render(<Providers api={api} language={language}><RadioPage /></Providers>);
}

describe('RadioPage', () => {
  afterEach(() => {
    cleanup();
    vi.useRealTimers();
  });

  it('以只读语义显示 Region，并让 AS923-2 精确填入八个受控频点和 MHz 回显', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);

    const region = await screen.findByRole('group', { name: '区域标准 Region' });
    expect(region).toHaveTextContent('AS923');
    expect(region.querySelector('input, select, textarea')).toBeNull();

    const plan = screen.getByRole('combobox', { name: '频段计划 Channel Plan' });
    await user.selectOptions(plan, 'AS923-2');

    expect(screen.getByLabelText('CH1 · radio_0')).toHaveValue('921400000');
    expect(screen.getByLabelText('CH8 · radio_1')).toHaveValue('922800000');
    expect(screen.getByText('921.400 MHz')).toBeInTheDocument();
    expect(screen.getByText('922.800 MHz')).toBeInTheDocument();
  });

  it('手动编辑频点后把计划切换为 custom，并保持 Hz 输入可控', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);
    const plan = await screen.findByRole('combobox', { name: '频段计划 Channel Plan' });
    await user.selectOptions(plan, 'AS923-2');

    const channel = screen.getByLabelText('CH1 · radio_0');
    await user.clear(channel);
    await user.type(channel, '920300000');

    expect(plan).toHaveValue('');
    expect(screen.getByText('已手动修改，不再匹配任何标准计划。')).toBeInTheDocument();
    expect(channel).toHaveValue('920300000');
    expect(screen.getByText('920.300 MHz')).toBeInTheDocument();
  });

  it('交换标准计划中的两个信道后立即显示 custom，并以升序错误阻止保存', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);

    const plan = await screen.findByRole('combobox', { name: '频段计划 Channel Plan' });
    const first = screen.getByLabelText('CH1 · radio_0');
    const second = screen.getByLabelText('CH2 · radio_0');
    fireEvent.change(first, { target: { value: '922200000' } });
    fireEvent.change(second, { target: { value: '922000000' } });
    fireEvent.blur(second);

    expect(plan).toHaveValue('');
    expect(screen.getByText('已手动修改，不再匹配任何标准计划。')).toBeInTheDocument();
    expect(screen.getByRole('alert')).toHaveTextContent('严格升序');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('本地显示 radio chain 跨度错误并阻止保存', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);

    const channel = await screen.findByLabelText('CH1 · radio_0');
    await user.clear(channel);
    await user.type(channel, '921000000');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));

    expect(screen.getByRole('alert')).toHaveTextContent('radio_0');
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('按 API 映射显示 EU868 的五个 radio0 和三个 radio1', async () => {
    const api = createApi({
      ...LORA_CONFIG,
      region: 'EU868',
      chan_freqs: [
        867_100_000, 867_300_000, 867_500_000, 867_700_000,
        867_900_000, 868_100_000, 868_300_000, 868_500_000,
      ],
      chan_radios: [0, 0, 0, 0, 0, 1, 1, 1],
    });
    renderPage(api);

    expect(await screen.findByLabelText('CH1 · radio_0')).toHaveValue('867100000');
    expect(screen.getByLabelText('CH5 · radio_0')).toHaveValue('867900000');
    expect(screen.getByLabelText('CH6 · radio_1')).toHaveValue('868100000');
  });

  it('radio 映射损坏时显示错误并阻止保存', async () => {
    const user = userEvent.setup();
    const api = createApi({ ...LORA_CONFIG, chan_radios: [0, 0, 0] });
    renderPage(api);

    expect(await screen.findByRole('alert')).toHaveTextContent('radio 映射');
    const channel = screen.getByLabelText('CH1 · radio_0');
    await user.clear(channel);
    fireEvent.blur(channel);
    expect(screen.getByText(/设备返回的 radio 映射/)).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('BasicStation 明确提示 LNS controls channels', async () => {
    const api = createApi({ ...LORA_CONFIG, uplink_driver: 'station' });
    renderPage(api, 'en');

    const warning = await screen.findByRole('note');
    expect(warning).toHaveTextContent('BasicStation');
    expect(warning).toHaveTextContent('LNS controls channels');
  });

  it('一次 PUT 精确提交频点、标准 LoRa、全部 Beacon 字段和 restart，且不含 region', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);

    await user.click(await screen.findByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(api.putLora).toHaveBeenCalledOnce());

    const payload = vi.mocked(api.putLora).mock.calls[0]?.[0] as LoraUpdate;
    expect(payload).toEqual({
      chan_freqs: LORA_CONFIG.chan_freqs,
      chan_Lora_std: LORA_CONFIG.chan_Lora_std,
      beacon_period: 0,
      beacon_freq_hz: 869_525_000,
      beacon_datarate: 9,
      beacon_bw_hz: 125_000,
      beacon_power: 14,
      beacon_infodesc: 0,
      restart: true,
    });
    expect(payload).not.toHaveProperty('region');
    expect(payload).not.toHaveProperty('chan_radios');
    expect(Object.keys(payload)).toHaveLength(9);
  });

  it('显式投影真实 GET 的标准信道扩展字段，PUT 不夹带 implicit 字段', async () => {
    const user = userEvent.setup();
    const config = {
      ...LORA_CONFIG,
      chan_Lora_std: {
        ...LORA_CONFIG.chan_Lora_std,
        implicit_hdr: false,
        implicit_payload_length: 17,
        implicit_crc_en: false,
        implicit_coderate: 1,
      },
    } as LoraConfig;
    const api = createApi(config);
    renderPage(api);

    await user.click(await screen.findByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(api.putLora).toHaveBeenCalledOnce());

    const payload = vi.mocked(api.putLora).mock.calls[0]?.[0] as LoraUpdate;
    expect(payload.chan_Lora_std).toEqual({
      enable: true,
      radio: 1,
      if: -200_000,
      bandwidth: 250_000,
      spread_factor: 7,
    });
    expect(payload.chan_Lora_std).not.toHaveProperty('implicit_hdr');
    expect(payload.chan_Lora_std).not.toHaveProperty('implicit_payload_length');
    expect(payload.chan_Lora_std).not.toHaveProperty('implicit_crc_en');
    expect(payload.chan_Lora_std).not.toHaveProperty('implicit_coderate');
  });

  it('旧固件稀疏响应使用参考默认值，并仍提交完整标准信道与 Beacon 字段', async () => {
    const user = userEvent.setup();
    const sparseConfig = {
      gateway_id: LORA_CONFIG.gateway_id,
      server_address: LORA_CONFIG.server_address,
      region: LORA_CONFIG.region,
      serv_port_up: LORA_CONFIG.serv_port_up,
      serv_port_down: LORA_CONFIG.serv_port_down,
      keepalive_interval: LORA_CONFIG.keepalive_interval,
      stat_interval: LORA_CONFIG.stat_interval,
      push_timeout_ms: LORA_CONFIG.push_timeout_ms,
      chan_freqs: LORA_CONFIG.chan_freqs,
      chan_radios: LORA_CONFIG.chan_radios,
      uplink_driver: 'pktfwd',
    } as LoraConfig;
    const api = createApi(sparseConfig);
    renderPage(api);

    expect(await screen.findByLabelText('IF 偏移 (Hz)')).toHaveValue('0');
    expect(screen.getByRole('combobox', { name: 'Radio' })).toHaveValue('1');
    expect(screen.getByRole('combobox', { name: '带宽 Bandwidth' })).toHaveValue('250000');
    expect(screen.getByRole('combobox', { name: '扩频因子 SF' })).toHaveValue('7');
    expect(screen.getByLabelText('周期 (s)')).toHaveValue('0');
    expect(screen.getByLabelText('频率 (Hz)')).toHaveValue('869525000');
    expect(screen.getByLabelText('Datarate (SF)')).toHaveValue('9');
    expect(screen.getByLabelText('带宽 (Hz)')).toHaveValue('125000');
    expect(screen.getByLabelText('发射功率 (dBm)')).toHaveValue('14');
    expect(screen.getByLabelText('InfoDesc')).toHaveValue('0');

    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(api.putLora).toHaveBeenCalledOnce());
    expect(vi.mocked(api.putLora).mock.calls[0]?.[0]).toMatchObject({
      chan_Lora_std: { enable: false, radio: 1, if: 0, bandwidth: 250_000, spread_factor: 7 },
      beacon_period: 0,
      beacon_freq_hz: 869_525_000,
      beacon_datarate: 9,
      beacon_bw_hz: 125_000,
      beacon_power: 14,
      beacon_infodesc: 0,
    });
  });

  it('空串和仅负号保持为字符串草稿，blur 后显示关联字段错误且阻止 PUT', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);

    const frequency = await screen.findByLabelText('CH1 · radio_0');
    fireEvent.change(frequency, { target: { value: '' } });
    expect(frequency).toHaveValue('');
    fireEvent.blur(frequency);
    expect(frequency).toHaveAttribute('aria-invalid', 'true');
    expect(frequency.getAttribute('aria-describedby')).toContain('radio-frequency-0-error');

    const standardIf = screen.getByLabelText('IF 偏移 (Hz)');
    fireEvent.change(standardIf, { target: { value: '-' } });
    expect(standardIf).toHaveValue('-');
    fireEvent.blur(standardIf);
    expect(standardIf).toHaveAttribute('aria-invalid', 'true');
    expect(standardIf.getAttribute('aria-describedby')).toContain('radio-standard-if-error');

    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it.each(['NaN', 'Infinity', '1e3', '0x10', '9007199254740992'])(
    '严格拒绝非十进制或非安全整数草稿 %s',
    async (draft) => {
      const user = userEvent.setup();
      const api = createApi();
      renderPage(api);

      const power = await screen.findByLabelText('发射功率 (dBm)');
      fireEvent.change(power, { target: { value: draft } });
      expect(power).toHaveValue(draft);
      fireEvent.blur(power);
      expect(power).toHaveAttribute('aria-invalid', 'true');
      expect(power.getAttribute('aria-describedby')).toContain('radio-beacon-power-error');

      await user.click(screen.getByRole('button', { name: '保存并应用' }));
      expect(api.putLora).not.toHaveBeenCalled();
      cleanup();
    },
  );

  it('合法负 IF 与负功率在 blur 和保存时保持精确整数', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);

    const standardIf = await screen.findByLabelText('IF 偏移 (Hz)');
    fireEvent.change(standardIf, { target: { value: '-350000' } });
    fireEvent.blur(standardIf);
    const power = screen.getByLabelText('发射功率 (dBm)');
    fireEvent.change(power, { target: { value: '-12' } });
    fireEvent.blur(power);
    expect(standardIf).not.toHaveAttribute('aria-invalid', 'true');
    expect(power).not.toHaveAttribute('aria-invalid', 'true');

    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(api.putLora).toHaveBeenCalledOnce());
    expect(vi.mocked(api.putLora).mock.calls[0]?.[0]).toMatchObject({
      chan_Lora_std: { if: -350_000 },
      beacon_power: -12,
    });
  });

  it('频率指数格式显示字段错误并阻止 PUT', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);

    const frequency = await screen.findByLabelText('CH1 · radio_0');
    fireEvent.change(frequency, { target: { value: '1e3' } });
    expect(frequency).toHaveValue('1e3');
    fireEvent.blur(frequency);
    expect(frequency).toHaveAttribute('aria-invalid', 'true');
    await user.click(screen.getByRole('button', { name: '保存并应用' }));
    expect(api.putLora).not.toHaveBeenCalled();
  });

  it('保存 pending 时锁定所有编辑和危险操作控件', async () => {
    const user = userEvent.setup();
    let resolveSave: ((value: { applied: boolean; restart_scheduled: boolean }) => void) | undefined;
    const api = createApi();
    api.putLora = vi.fn((_body: LoraUpdate) => new Promise<{ applied: boolean; restart_scheduled: boolean }>((resolve) => { resolveSave = resolve; }));
    renderPage(api);

    await user.click(await screen.findByRole('button', { name: '保存并应用' }));
    await waitFor(() => expect(api.putLora).toHaveBeenCalledOnce());

    expect(screen.getByLabelText('CH1 · radio_0')).toBeDisabled();
    expect(screen.getByRole('combobox', { name: '频段计划 Channel Plan' })).toBeDisabled();
    expect(screen.getByRole('checkbox', { name: '启用' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '保存中…' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重置' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重启 LoRa 转发器' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重启系统' })).toBeDisabled();

    await act(async () => resolveSave?.({ applied: true, restart_scheduled: true }));
  });

  it('Packet Forwarder 根据 restart_scheduled 显示已安排本地重启，不声称已即时应用', async () => {
    const user = userEvent.setup();
    const api = createApi({ ...LORA_CONFIG, uplink_driver: 'station' });
    api.putLora = vi.fn(async () => ({
      applied: true,
      restart_scheduled: true,
      note: 'packet forwarder restart scheduled',
    }));
    renderPage(api);

    await user.click(await screen.findByRole('button', { name: '保存并应用' }));
    const dialog = screen.getByRole('dialog', { name: '当前是 BasicStation 驱动' });
    await user.click(within(dialog).getByRole('button', { name: '仍然保存' }));
    const toast = await screen.findByRole('status');
    expect(toast).toHaveTextContent('Packet Forwarder 重启已安排');
    expect(toast).toHaveTextContent('配置将在本地重启完成后生效');
    expect(toast).not.toHaveTextContent('已保存并应用');
  });

  it('仅凭 station note 显示已持久化且仍由 LNS 控制', async () => {
    const user = userEvent.setup();
    const api = createApi();
    api.putLora = vi.fn(async () => ({
      applied: true,
      restart_scheduled: false,
      note: 'pkt_fwd not running (station mode?) — change persisted',
    }));
    renderPage(api);

    await user.click(await screen.findByRole('button', { name: '保存并应用' }));
    const toast = await screen.findByRole('status');
    expect(toast).toHaveTextContent('无线参数已持久化');
    expect(toast).toHaveTextContent('仍由 LNS 控制');
    expect(toast).not.toHaveTextContent('已保存并应用');
    expect(toast).not.toHaveTextContent('自动重启');
  });

  it.each([
    ['pktfwd', '无线参数已持久化', '本地 LoRa 转发器未安排重启'],
    ['station', '无线参数已持久化', '仍由 LNS 控制'],
  ] as const)('无明确后端信号时回退到加载时 %s 驱动反馈', async (uplinkDriver, title, message) => {
    const user = userEvent.setup();
    const api = createApi({ ...LORA_CONFIG, uplink_driver: uplinkDriver });
    api.putLora = vi.fn(async () => ({ applied: true, restart_scheduled: false }));
    renderPage(api);

    await user.click(await screen.findByRole('button', { name: '保存并应用' }));
    if (uplinkDriver === 'station') {
      await user.click(within(screen.getByRole('dialog', { name: '当前是 BasicStation 驱动' })).getByRole('button', { name: '仍然保存' }));
    }
    const toast = await screen.findByRole('status');
    expect(toast).toHaveTextContent(title);
    expect(toast).toHaveTextContent(message);
  });

  it.each([
    ['zh', '请输入十进制整数，不支持空值、单独负号、指数或其他格式。'],
    ['en', 'Enter a decimal integer; empty, sign-only, exponent, and other formats are not supported.'],
    ['ja', '10 進整数を入力してください。空欄、符号のみ、指数表記、その他の形式は使用できません。'],
    ['es', 'Introduce un entero decimal; no se admiten valores vacíos, solo el signo, exponentes ni otros formatos.'],
  ] as const)('四语言都提供严格整数字段错误：%s', async (language, expected) => {
    const api = createApi();
    renderPage(api, language);
    const standardIf = await screen.findByLabelText(language === 'zh' ? 'IF 偏移 (Hz)' : /IF/);
    fireEvent.change(standardIf, { target: { value: '-' } });
    fireEvent.blur(standardIf);
    expect(screen.getByText(expected)).toBeInTheDocument();
  });

  it('LoRa 与系统重启都先显示影响确认，确认前不调用 API', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);
    await screen.findByRole('heading', { name: '无线参数' });

    await user.click(screen.getByRole('button', { name: '重启 LoRa 转发器' }));
    let dialog = screen.getByRole('dialog', { name: '重启 LoRa 转发器？' });
    expect(dialog).toHaveTextContent('LoRa 上下行中断约 3–10 秒');
    expect(api.restart).not.toHaveBeenCalled();
    await user.click(within(dialog).getByRole('button', { name: '确认重启' }));
    await waitFor(() => expect(api.restart).toHaveBeenCalledWith('lora'));

    await user.click(screen.getByRole('button', { name: '重启系统' }));
    dialog = screen.getByRole('dialog', { name: '重启整台网关？' });
    expect(dialog).toHaveTextContent('Web 管理和网络连接');
    expect(api.restart).toHaveBeenCalledTimes(1);
    await user.click(within(dialog).getByRole('button', { name: '确认重启' }));
    await waitFor(() => expect(api.restart).toHaveBeenLastCalledWith('system'));
  });

  it('危险重启确认打开期间锁定整个编辑器，取消后恢复', async () => {
    const user = userEvent.setup();
    const api = createApi();
    renderPage(api);
    await screen.findByRole('heading', { name: '无线参数' });

    await user.click(screen.getByRole('button', { name: '重启 LoRa 转发器' }));
    const dialog = screen.getByRole('dialog', { name: '重启 LoRa 转发器？' });
    expect(screen.getByLabelText('CH1 · radio_0')).toBeDisabled();
    expect(screen.getByRole('combobox', { name: '频段计划 Channel Plan' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '保存并应用' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重置' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重启 LoRa 转发器' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '重启系统' })).toBeDisabled();

    await user.click(within(dialog).getByRole('button', { name: '取消' }));
    expect(api.restart).not.toHaveBeenCalled();
    await waitFor(() => expect(screen.getByLabelText('CH1 · radio_0')).toBeEnabled());
    expect(screen.getByRole('button', { name: '保存并应用' })).toBeEnabled();
    expect(screen.getByRole('button', { name: '重启系统' })).toBeEnabled();
  });

  it('危险重启 API 失败后清理锁并允许再次操作', async () => {
    const user = userEvent.setup();
    const api = createApi();
    api.restart = vi.fn().mockRejectedValueOnce(new Error('restart transport offline')).mockResolvedValueOnce({ restarted: true });
    renderPage(api);
    await screen.findByRole('heading', { name: '无线参数' });

    await user.click(screen.getByRole('button', { name: '重启 LoRa 转发器' }));
    await user.click(within(screen.getByRole('dialog', { name: '重启 LoRa 转发器？' })).getByRole('button', { name: '确认重启' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('restart transport offline');
    await waitFor(() => expect(screen.getByRole('button', { name: '重启系统' })).toBeEnabled());

    await user.click(screen.getByRole('button', { name: '重启系统' }));
    expect(screen.getByRole('dialog', { name: '重启整台网关？' })).toBeInTheDocument();
  });

  it('加载错误保留技术详情并可通过可访问的重试按钮恢复', async () => {
    const user = userEvent.setup();
    const api = createApi();
    api.getLora = vi.fn().mockRejectedValueOnce(new Error('radio transport offline')).mockResolvedValueOnce(LORA_CONFIG);
    renderPage(api);

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('radio transport offline');
    await user.click(within(alert).getByRole('button', { name: '重试' }));

    expect(await screen.findByRole('heading', { name: '频段与频点' })).toBeInTheDocument();
    expect(api.getLora).toHaveBeenCalledTimes(2);
  });

  it('超时中止请求并显示可重试的超时状态', async () => {
    vi.useFakeTimers();
    let requestSignal: AbortSignal | undefined;
    const api = createApi();
    api.getLora = vi.fn((signal?: AbortSignal) => {
      requestSignal = signal;
      return new Promise<LoraConfig>(() => undefined);
    });
    renderPage(api);

    await act(async () => {
      vi.advanceTimersByTime(10_000);
      await Promise.resolve();
    });

    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent('请求超时');
    expect(within(alert).getByRole('button', { name: '重试' })).toBeInTheDocument();
    expect(requestSignal?.aborted).toBe(true);
  });
});
