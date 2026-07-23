import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { FileSystemState, UploadResult } from '../../api/types';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import { FilesPage } from './FilesPage';

const FS: FileSystemState = {
  total: 2_424_832,
  used: 431_104,
  free: 1_993_728,
  files: [
    { path: 'global_conf.json', size: 4_096 },
    { path: 'web/index.html', size: 118_272 },
  ],
};

function Providers({ api, children }: { api: GatewayApi; children: ReactNode }) {
  return (
    <ApiProvider api={api}>
      <I18nProvider initialLanguage="en">
        <ToastProvider durationMs={60_000}>
          <DialogProvider>{children}</DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}

function apiFor(overrides: Partial<GatewayApi> = {}): GatewayApi {
  return createGatewayApiStub({ fsList: vi.fn(async () => FS), fsUpload: vi.fn(async () => ({ ok: true })), ...overrides });
}

function renderPage(api = apiFor()) {
  return render(<Providers api={api}><FilesPage /></Providers>);
}

function uploadFile(name: string, size = 3): File {
  const selected = new File([new Uint8Array(size)], name);
  Object.defineProperty(selected, 'arrayBuffer', {
    value: vi.fn(async () => new Uint8Array(size).buffer),
  });
  return selected;
}

describe('FilesPage', () => {
  afterEach(() => {
    cleanup();
    vi.useRealTimers();
    vi.restoreAllMocks();
  });

  it('显示 loading、error、timeout、empty 并支持重试和刷新', async () => {
    let rejectFirst: ((error: Error) => void) | undefined;
    const fsList = vi.fn()
      .mockImplementationOnce(() => new Promise<FileSystemState>((_resolve, reject) => { rejectFirst = reject; }))
      .mockResolvedValueOnce({ ...FS, files: [] })
      .mockResolvedValue(FS);
    renderPage(apiFor({ fsList }));
    expect(screen.getByRole('status')).toHaveTextContent('Loading');

    await act(async () => { rejectFirst?.(new Error('device offline')); await Promise.resolve(); });
    expect(screen.getByRole('alert')).toHaveTextContent('device offline');
    fireEvent.click(within(screen.getByRole('alert')).getByRole('button', { name: 'Retry' }));
    expect(await screen.findByText('The file system is empty.')).toBeInTheDocument();

    await userEvent.setup().click(screen.getByRole('button', { name: 'Refresh' }));
    expect(await screen.findByText('web/index.html')).toBeInTheDocument();

    const pending = vi.fn(() => new Promise<FileSystemState>(() => undefined));
    cleanup();
    vi.useFakeTimers();
    renderPage(apiFor({ fsList: pending }));
    await act(async () => vi.advanceTimersByTimeAsync(10_000));
    expect(screen.getByRole('alert')).toHaveTextContent('timed out');
  });

  it('点击已有文件会选择它所在的目录', async () => {
    const user = userEvent.setup();
    renderPage();
    await user.click(await screen.findByRole('button', { name: 'Use directory web/' }));
    expect(screen.getByRole('textbox', { name: 'Target directory' })).toHaveValue('web/');
    await user.click(screen.getByRole('button', { name: 'Use root directory' }));
    expect(screen.getByRole('textbox', { name: 'Target directory' })).toHaveValue('');
  });

  it('覆盖 web/ 前说明页面可能无法打开，取消时零上传', async () => {
    const fsUpload = vi.fn();
    const user = userEvent.setup();
    renderPage(apiFor({ fsUpload }));
    await screen.findByText('web/index.html');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [uploadFile('index.html')] } });
    await user.click(screen.getByRole('button', { name: 'Upload selected files' }));
    const dialog = screen.getByRole('dialog');
    expect(dialog).toHaveTextContent('web/');
    expect(dialog).toHaveTextContent('console may become unavailable');
    await user.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(fsUpload).not.toHaveBeenCalled();
  });

  it('严格串行上传，逐项显示进度和错误，并报告最终成功/失败计数', async () => {
    const first = uploadFile('one.txt', 10);
    const second = uploadFile('two.txt', 20);
    let resolveFirst: ((result: UploadResult) => void) | undefined;
    let progressFirst: ((fraction: number) => void) | undefined;
    let progressSecond: ((fraction: number) => void) | undefined;
    const fsUpload = vi.fn()
      .mockImplementationOnce((_target: string, _data: ArrayBuffer, onProgress: (fraction: number) => void) => {
        progressFirst = onProgress;
        return new Promise<UploadResult>((resolve) => { resolveFirst = resolve; });
      })
      .mockImplementationOnce((_target: string, _data: ArrayBuffer, onProgress: (fraction: number) => void) => {
        progressSecond = onProgress;
        return Promise.reject(new Error('disk full'));
      });
    const user = userEvent.setup();
    renderPage(apiFor({ fsUpload }));
    await screen.findByText('web/index.html');
    await user.clear(screen.getByRole('textbox', { name: 'Target directory' }));
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [first, second] } });
    await user.click(screen.getByRole('button', { name: 'Upload selected files' }));

    await waitFor(() => expect(fsUpload).toHaveBeenCalledTimes(1));
    act(() => progressFirst?.(0.45));
    expect(screen.getByText('45%')).toBeInTheDocument();
    expect(screen.getByText('Ready', { selector: '[data-upload-status]' })).toBeInTheDocument();
    await act(async () => { resolveFirst?.({ ok: true }); await Promise.resolve(); });
    await waitFor(() => expect(fsUpload).toHaveBeenCalledTimes(2));
    expect(progressSecond).toBeTypeOf('function');
    expect(fsUpload.mock.calls.map(([target]) => target)).toEqual(['one.txt', 'two.txt']);
    await screen.findByText('disk full');
    expect(screen.getByRole('status', { name: 'Upload summary' })).toHaveTextContent('1 succeeded · 1 failed');
  });

  it('卸载后忽略迟到完成，不继续后续上传或产生 Toast', async () => {
    let resolveUpload: ((result: UploadResult) => void) | undefined;
    let signal: AbortSignal | undefined;
    const fsUpload = vi.fn((_target: string, _data: ArrayBuffer, _progress: (fraction: number) => void, nextSignal?: AbortSignal) => {
      signal = nextSignal;
      return new Promise<UploadResult>((resolve) => { resolveUpload = resolve; });
    });
    const view = renderPage(apiFor({ fsUpload }));
    await screen.findByText('web/index.html');
    fireEvent.change(screen.getByRole('textbox', { name: 'Target directory' }), { target: { value: '' } });
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [uploadFile('one.txt'), uploadFile('two.txt')] } });
    fireEvent.click(screen.getByRole('button', { name: 'Upload selected files' }));
    await waitFor(() => expect(fsUpload).toHaveBeenCalledOnce());
    expect(signal?.aborted).toBe(false);
    view.unmount();
    expect(signal?.aborted).toBe(true);
    await act(async () => { resolveUpload?.({ ok: true }); await Promise.resolve(); });
    expect(fsUpload).toHaveBeenCalledOnce();
    expect(screen.queryByRole('status', { name: 'Upload summary' })).not.toBeInTheDocument();
  });

  it('后端错误名与对象原型同名时仍按普通技术详情显示', async () => {
    const fsUpload = vi.fn(async () => { throw new Error('toString'); });
    renderPage(apiFor({ fsUpload }));
    await screen.findByText('web/index.html');
    fireEvent.change(screen.getByRole('textbox', { name: 'Target directory' }), { target: { value: '' } });
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [uploadFile('one.txt')] } });
    fireEvent.click(screen.getByRole('button', { name: 'Upload selected files' }));
    expect(await screen.findByText('toString', { selector: '[data-upload-status]' })).toBeInTheDocument();
  });

  it('部分失败后只重试运行时失败项，跳过 done 与永久无效项并重算最终计数', async () => {
    const fsUpload = vi.fn()
      .mockResolvedValueOnce({ ok: true })
      .mockRejectedValueOnce(new Error('temporary failure'))
      .mockResolvedValueOnce({ ok: true });
    const user = userEvent.setup();
    renderPage(apiFor({ fsUpload }));
    await screen.findByText('web/index.html');
    await user.clear(screen.getByRole('textbox', { name: 'Target directory' }));
    fireEvent.change(screen.getByTestId('upload-input'), {
      target: { files: [uploadFile('one.txt'), uploadFile('two.txt'), uploadFile('bad!.txt')] },
    });

    await user.click(screen.getByRole('button', { name: 'Upload selected files' }));
    await waitFor(() => expect(screen.getByRole('status', { name: 'Upload summary' })).toHaveTextContent('1 succeeded · 2 failed'));
    expect(fsUpload.mock.calls.map(([target]) => target)).toEqual(['one.txt', 'two.txt']);

    await user.click(screen.getByRole('button', { name: 'Upload selected files' }));
    await waitFor(() => expect(fsUpload).toHaveBeenCalledTimes(3));
    expect(fsUpload.mock.calls.map(([target]) => target)).toEqual(['one.txt', 'two.txt', 'two.txt']);
    expect(screen.getByRole('status', { name: 'Upload summary' })).toHaveTextContent('2 succeeded · 1 failed');
    expect(screen.getByText('The target path contains an invalid character')).toBeInTheDocument();
  });

  it('运行时错误文本与校验错误码同名时仍可重试', async () => {
    const fsUpload = vi.fn()
      .mockRejectedValueOnce(new Error('invalid-path'))
      .mockResolvedValueOnce({ ok: true });
    const user = userEvent.setup();
    renderPage(apiFor({ fsUpload }));
    await screen.findByText('web/index.html');
    await user.clear(screen.getByRole('textbox', { name: 'Target directory' }));
    fireEvent.change(screen.getByTestId('upload-input'), {
      target: { files: [uploadFile('one.txt')] },
    });

    await user.click(screen.getByRole('button', { name: 'Upload selected files' }));
    await waitFor(() => expect(screen.getByRole('status', { name: 'Upload summary' })).toHaveTextContent('0 succeeded · 1 failed'));
    expect(screen.getByRole('status', { name: 'Status for one.txt' })).toHaveTextContent('invalid-path');

    const retry = screen.getByRole('button', { name: 'Upload selected files' });
    expect(retry).toBeEnabled();
    await user.click(retry);
    await waitFor(() => expect(fsUpload).toHaveBeenCalledTimes(2));
    expect(screen.getByRole('status', { name: 'Upload summary' })).toHaveTextContent('1 succeeded · 0 failed');
  });

  it('用语义列表组织上传项，并通过命名 live status 宣告完成与失败', async () => {
    const fsUpload = vi.fn()
      .mockResolvedValueOnce({ ok: true })
      .mockRejectedValueOnce(new Error('disk full'));
    const user = userEvent.setup();
    renderPage(apiFor({ fsUpload }));
    await screen.findByText('web/index.html');
    await user.clear(screen.getByRole('textbox', { name: 'Target directory' }));
    fireEvent.change(screen.getByTestId('upload-input'), {
      target: { files: [uploadFile('one.txt'), uploadFile('two.txt')] },
    });

    const list = screen.getByRole('list', { name: 'Selected files' });
    expect(within(list).getAllByRole('listitem')).toHaveLength(2);
    expect(within(list).getByRole('status', { name: 'Status for one.txt' })).toHaveTextContent('Ready');

    await user.click(screen.getByRole('button', { name: 'Upload selected files' }));
    expect(await within(list).findByRole('status', { name: 'Status for one.txt' })).toHaveTextContent('Done');
    expect(within(list).getByRole('status', { name: 'Status for two.txt' })).toHaveTextContent('disk full');
    expect(within(list).queryAllByText(/%/)).toHaveLength(0);
  });
});
