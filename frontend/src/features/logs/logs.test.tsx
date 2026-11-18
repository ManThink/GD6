import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { LogEntry, LogResponse } from '../../api/types';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { catalogs, type Language } from '../../i18n/catalog';
import { I18nProvider } from '../../i18n/I18nProvider';
import { LogsPage } from './LogsPage';

function entry(
  seq: number,
  level: LogEntry['level'],
  tag: string,
  msg: string,
): LogEntry {
  return { seq, ts_ms: 8_465_000 + seq, level, tag, msg };
}

const FIRST = entry(1, 'INFO', 'pkt_fwd', 'Gateway started');
const SECOND = entry(2, 'WARN', 'mqtt_bridge', 'Broker retry');

function apiFor(overrides: Partial<GatewayApi> = {}): GatewayApi {
  return createGatewayApiStub({
    logs: vi.fn(async (): Promise<LogResponse> => ({ entries: [], last_seq: 0 })),
    logsClear: vi.fn(async () => ({ ok: true })),
    logsDownload: vi.fn(async () => new Blob(['system log\n'], { type: 'text/plain' })),
    ...overrides,
  });
}

function Providers({
  api,
  children,
  language = 'en',
}: {
  api: GatewayApi;
  children: ReactNode;
  language?: Language;
}) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage={language}>
        <ToastProvider durationMs={60_000}>
          <DialogProvider>{children}</DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

function renderPage(api: GatewayApi, language: Language = 'en') {
  return render(
    <Providers api={api} language={language}>
      <LogsPage />
    </Providers>,
  );
}

describe('LogsPage', () => {
  afterEach(() => {
    cleanup();
    vi.useRealTimers();
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
  });

  it('显示网关记录的本地时间，兼容未对时和旧固件的启动时间', async () => {
    const localTime = '2026-11-18 14:21:24.123 +0800';
    const logs = vi.fn(async () => ({
      entries: [{ ...FIRST, local_time: localTime }, { ...SECOND, local_time: '' }, entry(3, 'INFO', 'web', 'legacy')],
      last_seq: 3,
    }));
    renderPage(apiFor({ logs }));
    const timestamp = await screen.findByText(localTime);
    expect(timestamp).toHaveAttribute('title', '8465.001 s');
    expect(screen.getByText('8465.002')).toBeInTheDocument();
    expect(screen.getByText('8465.003')).toBeInTheDocument();
  });

  it('初始加载后每两秒增量轮询，并用 last_seq 推进 after', async () => {
    vi.useFakeTimers();
    const logs = vi.fn()
      .mockResolvedValueOnce({ entries: [FIRST], last_seq: 7 })
      .mockResolvedValueOnce({ entries: [FIRST, SECOND], last_seq: 9 });
    const api = apiFor({ logs });
    renderPage(api);

    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(screen.getByText('Gateway started')).toBeInTheDocument();
    expect(logs).toHaveBeenNthCalledWith(1, 0, 200, expect.any(AbortSignal));

    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(logs).toHaveBeenNthCalledWith(2, 7, 200, expect.any(AbortSignal));
    expect(screen.getByText('Broker retry')).toBeInTheDocument();
    expect(screen.getAllByText('Gateway started')).toHaveLength(1);
  });

  it('暂停会停止并中止轮询，恢复后立即从原 after 继续', async () => {
    vi.useFakeTimers();
    const signals: AbortSignal[] = [];
    const logs = vi.fn()
      .mockImplementationOnce((_after: number, _max: number, signal?: AbortSignal) => {
        if (signal) signals.push(signal);
        return new Promise<LogResponse>((_resolve, reject) => {
          signal?.addEventListener(
            'abort',
            () => reject(new DOMException('Aborted', 'AbortError')),
            { once: true },
          );
        });
      })
      .mockImplementationOnce((_after: number, _max: number, signal?: AbortSignal) => {
        if (signal) signals.push(signal);
        return Promise.resolve({ entries: [FIRST], last_seq: 12 });
      });
    renderPage(apiFor({ logs }));
    await act(async () => vi.advanceTimersByTimeAsync(0));

    fireEvent.click(screen.getByRole('button', { name: 'Pause' }));
    expect(signals[0]?.aborted).toBe(true);
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    await act(async () => vi.advanceTimersByTimeAsync(4_000));
    expect(logs).toHaveBeenCalledTimes(1);

    fireEvent.click(screen.getByRole('button', { name: 'Resume' }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(logs).toHaveBeenCalledTimes(2);
    expect(logs).toHaveBeenLastCalledWith(0, 200, expect.any(AbortSignal));
    expect(screen.getByText('Gateway started')).toBeInTheDocument();
  });

  it('单次日志请求在轮询间隔前超时，中止底层请求并可重试恢复', async () => {
    vi.useFakeTimers();
    let requestSignal: AbortSignal | undefined;
    const logs = vi.fn()
      .mockImplementationOnce((_after: number, _max: number, signal?: AbortSignal) => {
        requestSignal = signal;
        return new Promise<LogResponse>((_resolve, reject) => {
          signal?.addEventListener(
            'abort',
            () => reject(new DOMException('Aborted', 'AbortError')),
            { once: true },
          );
        });
      })
      .mockResolvedValueOnce({ entries: [SECOND], last_seq: 2 });
    renderPage(apiFor({ logs }));
    await act(async () => vi.advanceTimersByTimeAsync(0));

    await act(async () => vi.advanceTimersByTimeAsync(1_499));
    expect(requestSignal?.aborted).toBe(false);
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    await act(async () => vi.advanceTimersByTimeAsync(1));

    expect(requestSignal?.aborted).toBe(true);
    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent(catalogs.en['logs.timeoutTitle']);
    expect(alert).toHaveTextContent(catalogs.en['logs.timeoutMessage']);
    fireEvent.click(within(alert).getByRole('button', { name: 'Retry' }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(screen.getByText('Broker retry')).toBeInTheDocument();
    expect(screen.queryByText(catalogs.en['logs.timeoutTitle'])).not.toBeInTheDocument();
  });

  it('动态汇聚 tag，并执行精确 level/tag 与不区分大小写消息过滤', async () => {
    const api = apiFor({ logs: vi.fn(async () => ({ entries: [FIRST, SECOND], last_seq: 2 })) });
    const user = userEvent.setup();
    renderPage(api);

    const component = await screen.findByRole('combobox', { name: 'Component' });
    expect(within(component).getAllByRole('option').map((option) => option.textContent)).toEqual([
      'All',
      'pkt_fwd',
      'mqtt_bridge',
    ]);
    await user.selectOptions(screen.getByRole('combobox', { name: 'Level' }), 'WARN');
    await user.selectOptions(component, 'mqtt_bridge');
    await user.type(screen.getByRole('searchbox', { name: 'Message filter' }), 'BROKER');
    expect(screen.queryByText('Gateway started')).not.toBeInTheDocument();
    expect(screen.getByText('Broker retry')).toBeInTheDocument();
    expect(screen.getByText('1')).toBeInTheDocument();
  });

  it('仅在明确开启自动滚动时跟随新日志', async () => {
    vi.useFakeTimers();
    const logs = vi.fn()
      .mockResolvedValueOnce({ entries: [FIRST], last_seq: 1 })
      .mockResolvedValueOnce({ entries: [SECOND], last_seq: 2 });
    renderPage(apiFor({ logs }));
    const viewport = screen.getByRole('log', { name: 'Log entries' });
    let scrollHeight = 300;
    Object.defineProperty(viewport, 'scrollHeight', { configurable: true, get: () => scrollHeight });
    Object.defineProperty(viewport, 'scrollTop', { configurable: true, writable: true, value: 0 });

    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(viewport.scrollTop).toBe(300);
    fireEvent.click(screen.getByRole('checkbox', { name: 'Auto-scroll' }));
    viewport.scrollTop = 25;
    scrollHeight = 600;

    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(viewport.scrollTop).toBe(25);
    fireEvent.click(screen.getByRole('checkbox', { name: 'Auto-scroll' }));
    expect(viewport.scrollTop).toBe(600);
  });

  it('清空前说明不可恢复影响，确认后重置 entries、tag 和 after', async () => {
    const logs = vi.fn()
      .mockResolvedValueOnce({ entries: [FIRST], last_seq: 21 })
      .mockResolvedValue({ entries: [], last_seq: 0 });
    const logsClear = vi.fn(async () => ({ ok: true }));
    const api = apiFor({ logs, logsClear });
    const user = userEvent.setup();
    renderPage(api);
    await screen.findByText('Gateway started');

    await user.selectOptions(screen.getByRole('combobox', { name: 'Component' }), 'pkt_fwd');
    await user.click(screen.getByRole('button', { name: 'Clear' }));
    const firstDialog = screen.getByRole('dialog');
    expect(firstDialog).toHaveTextContent('discarded');
    expect(firstDialog).toHaveTextContent('cannot be recovered');
    expect(logsClear).not.toHaveBeenCalled();
    await user.click(within(firstDialog).getByRole('button', { name: 'Cancel' }));
    expect(logsClear).not.toHaveBeenCalled();

    await user.click(screen.getByRole('button', { name: 'Clear' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear logs' }));
    await waitFor(() => expect(logsClear).toHaveBeenCalledOnce());
    expect(screen.queryByText('Gateway started')).not.toBeInTheDocument();
    expect(screen.getByRole('combobox', { name: 'Component' })).toHaveValue('all');
    await waitFor(() => expect(logs).toHaveBeenLastCalledWith(0, 200, expect.any(AbortSignal)));
  });

  it('清空失败保留 entries 和 after，以本地化安全反馈报告后可重试', async () => {
    vi.useFakeTimers();
    const logs = vi.fn((after: number) => Promise.resolve({
      entries: after === 0 ? [FIRST] : [],
      last_seq: after === 0 ? 21 : after,
    }));
    const logsClear = vi.fn()
      .mockRejectedValueOnce(new Error('<b>device rejected</b>'))
      .mockResolvedValueOnce({ ok: true });
    renderPage(apiFor({ logs, logsClear }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(screen.getByText('Gateway started')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Clear' }));
    await act(async () => {
      fireEvent.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear logs' }));
      await Promise.resolve();
    });

    const failure = screen.getByRole('alert');
    expect(failure).toHaveTextContent(catalogs.en['logs.clearFailed']);
    expect(failure).toHaveTextContent('<b>device rejected</b>');
    expect(failure.querySelector('b')).toBeNull();
    expect(screen.getByText('Gateway started')).toBeInTheDocument();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(logs.mock.calls.slice(1).every(([after]) => after === 21)).toBe(true);

    fireEvent.click(screen.getByRole('button', { name: 'Clear' }));
    await act(async () => {
      fireEvent.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear logs' }));
      await Promise.resolve();
    });
    expect(logsClear).toHaveBeenCalledTimes(2);
    expect(screen.queryByText('Gateway started')).not.toBeInTheDocument();
    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(logs.mock.calls.some(([after]) => after === 0)).toBe(true);
  });

  it('成功清空后忽略清空前仍在途的响应，不能让旧日志回灌', async () => {
    vi.useFakeTimers();
    let resolveStale: ((value: LogResponse) => void) | undefined;
    const logs = vi.fn()
      .mockResolvedValueOnce({ entries: [FIRST], last_seq: 21 })
      .mockImplementationOnce(() => new Promise<LogResponse>((resolve) => { resolveStale = resolve; }))
      .mockResolvedValue({ entries: [], last_seq: 0 });
    renderPage(apiFor({ logs }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(logs).toHaveBeenCalledTimes(2);

    fireEvent.click(screen.getByRole('button', { name: 'Clear' }));
    await act(async () => {
      fireEvent.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear logs' }));
      await Promise.resolve();
    });
    expect(screen.queryByText('Gateway started')).not.toBeInTheDocument();

    await act(async () => {
      resolveStale?.({ entries: [entry(99, 'ERR', 'stale', 'old log after clear')], last_seq: 99 });
      await Promise.resolve();
    });
    expect(screen.queryByText('old log after clear')).not.toBeInTheDocument();
    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(logs).toHaveBeenLastCalledWith(0, 200, expect.any(AbortSignal));
  });

  it('下载 API 返回的 Blob，并使用固定文件名后清理临时 URL 与锚点', async () => {
    const blob = new Blob(['alpha\nbeta\n'], { type: 'text/plain' });
    const createObjectURL = vi.fn(() => 'blob:logs');
    const revokeObjectURL = vi.fn();
    vi.stubGlobal('URL', { ...URL, createObjectURL, revokeObjectURL });
    let download = '';
    let href = '';
    let wasConnected = false;
    vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(function click(this: HTMLAnchorElement) {
      download = this.download;
      href = this.href;
      wasConnected = this.isConnected;
    });
    const user = userEvent.setup();
    renderPage(apiFor({ logsDownload: vi.fn(async () => blob) }));

    await user.click(screen.getByRole('button', { name: 'Download' }));
    await waitFor(() => expect(createObjectURL).toHaveBeenCalledWith(blob));
    expect(await blob.text()).toBe('alpha\nbeta\n');
    expect(download).toBe('system-logs.txt');
    expect(href).toContain('blob:logs');
    expect(wasConnected).toBe(true);
    expect(revokeObjectURL).toHaveBeenCalledWith('blob:logs');
    expect(document.querySelector('a[download="system-logs.txt"]')).not.toBeInTheDocument();
  });

  it('即使触发下载失败，也会清理 URL 和临时锚点并给出错误反馈', async () => {
    const createObjectURL = vi.fn(() => 'blob:broken');
    const revokeObjectURL = vi.fn();
    vi.stubGlobal('URL', { ...URL, createObjectURL, revokeObjectURL });
    vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(() => {
      throw new Error('click blocked');
    });
    const user = userEvent.setup();
    renderPage(apiFor());

    await user.click(screen.getByRole('button', { name: 'Download' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('Download failed');
    expect(revokeObjectURL).toHaveBeenCalledWith('blob:broken');
    expect(document.querySelector('a[download="system-logs.txt"]')).not.toBeInTheDocument();
  });

  it('下载仍在等待时卸载会中止组件侧任务且不创建 URL', async () => {
    let resolveDownload: ((blob: Blob) => void) | undefined;
    const logsDownload = vi.fn(() => new Promise<Blob>((resolve) => { resolveDownload = resolve; }));
    const createObjectURL = vi.fn(() => 'blob:late');
    const revokeObjectURL = vi.fn();
    vi.stubGlobal('URL', { ...URL, createObjectURL, revokeObjectURL });
    const abort = vi.spyOn(AbortController.prototype, 'abort');
    const view = renderPage(apiFor({ logsDownload }));
    await screen.findByText('No matching logs.');
    fireEvent.click(screen.getByRole('button', { name: 'Download' }));
    await waitFor(() => expect(logsDownload).toHaveBeenCalledOnce());
    const abortsBeforeUnmount = abort.mock.calls.length;

    view.unmount();
    expect(abort.mock.calls.length - abortsBeforeUnmount).toBeGreaterThanOrEqual(2);
    await act(async () => {
      resolveDownload?.(new Blob(['late']));
      await Promise.resolve();
    });
    expect(createObjectURL).not.toHaveBeenCalled();
    expect(revokeObjectURL).not.toHaveBeenCalled();
    expect(document.querySelector('a[download="system-logs.txt"]')).not.toBeInTheDocument();
  });

  it('轮询失败时保留可见 entries，并可立即重试', async () => {
    vi.useFakeTimers();
    const logs = vi.fn()
      .mockResolvedValueOnce({ entries: [FIRST], last_seq: 1 })
      .mockRejectedValueOnce(new Error('serial link unavailable'))
      .mockResolvedValueOnce({ entries: [SECOND], last_seq: 2 });
    renderPage(apiFor({ logs }));
    await act(async () => vi.advanceTimersByTimeAsync(0));

    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(screen.getByText('Gateway started')).toBeInTheDocument();
    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent('serial link unavailable');
    fireEvent.click(within(alert).getByRole('button', { name: 'Retry' }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    expect(screen.getByText('Broker retry')).toBeInTheDocument();
    expect(screen.queryByText('serial link unavailable')).not.toBeInTheDocument();
  });

  it('已有 entries 但过滤结果为空时只呈现一个轮询错误', async () => {
    vi.useFakeTimers();
    const logs = vi.fn()
      .mockResolvedValueOnce({ entries: [FIRST], last_seq: 1 })
      .mockRejectedValueOnce(new Error('poll failed'));
    renderPage(apiFor({ logs }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    fireEvent.change(screen.getByRole('searchbox', { name: 'Message filter' }), {
      target: { value: 'not-present' },
    });

    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(screen.getAllByRole('alert')).toHaveLength(1);
    expect(screen.getByText('No matching logs.')).toHaveAttribute('role', 'status');
  });

  it('丢弃过期响应，并在卸载时中止请求和清理计时器', async () => {
    vi.useFakeTimers();
    let resolveFirst: ((value: LogResponse) => void) | undefined;
    const signals: AbortSignal[] = [];
    const logs = vi.fn((_after: number, _max: number, signal?: AbortSignal) => {
      if (signal) signals.push(signal);
      if (signals.length === 1) {
        return new Promise<LogResponse>((resolve) => { resolveFirst = resolve; });
      }
      return Promise.resolve({ entries: [SECOND], last_seq: 2 });
    });
    const view = renderPage(apiFor({ logs }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    await act(async () => vi.advanceTimersByTimeAsync(2_000));
    expect(signals[0]?.aborted).toBe(true);
    expect(screen.getByText('Broker retry')).toBeInTheDocument();

    await act(async () => {
      resolveFirst?.({ entries: [entry(99, 'ERR', 'stale', 'stale response')], last_seq: 99 });
      await Promise.resolve();
    });
    expect(screen.queryByText('stale response')).not.toBeInTheDocument();
    view.unmount();
    await act(async () => vi.advanceTimersByTimeAsync(10_000));
    expect(logs).toHaveBeenCalledTimes(2);
  });

  it('卸载会在 deadline 前中止 abort-aware 请求且不会显示错误', async () => {
    vi.useFakeTimers();
    let signal: AbortSignal | undefined;
    const logs = vi.fn((_after: number, _max: number, requestSignal?: AbortSignal) => {
      signal = requestSignal;
      return new Promise<LogResponse>((_resolve, reject) => {
        requestSignal?.addEventListener(
          'abort',
          () => reject(new DOMException('Aborted', 'AbortError')),
          { once: true },
        );
      });
    });
    const view = renderPage(apiFor({ logs }));
    await act(async () => vi.advanceTimersByTimeAsync(0));
    view.unmount();
    expect(signal?.aborted).toBe(true);
    await act(async () => vi.advanceTimersByTimeAsync(5_000));
    expect(logs).toHaveBeenCalledOnce();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('为加载、空数据、错误和四语言控件提供可访问文本', async () => {
    let rejectLoad: ((error: Error) => void) | undefined;
    const logs = vi.fn(() => new Promise<LogResponse>((_resolve, reject) => { rejectLoad = reject; }));
    const view = renderPage(apiFor({ logs }), 'ja');
    expect(screen.getByText(catalogs.ja['logs.loading'])).toHaveAttribute('role', 'status');
    await act(async () => rejectLoad?.(new Error('device busy')));
    expect(screen.getByRole('alert')).toHaveTextContent('device busy');
    expect(screen.getByRole('button', { name: catalogs.ja['common.actions.retry'] })).toBeInTheDocument();
    view.unmount();

    renderPage(apiFor(), 'es');
    expect(await screen.findByText(catalogs.es['logs.empty'])).toHaveAttribute('role', 'status');
    expect(screen.getByRole('checkbox', { name: catalogs.es['logs.autoScroll'] })).toBeInTheDocument();
    expect(catalogs.ja['logs.downloadFailed']).not.toBe(catalogs.en['logs.downloadFailed']);
    expect(catalogs.es['logs.clearMessage']).not.toBe(catalogs.en['logs.clearMessage']);
    expect(catalogs.ja['logs.timeoutTitle']).not.toBe(catalogs.en['logs.timeoutTitle']);
    expect(catalogs.es['logs.clearFailed']).not.toBe(catalogs.en['logs.clearFailed']);
  });
});
