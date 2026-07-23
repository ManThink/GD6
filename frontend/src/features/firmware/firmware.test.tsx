import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import type { ReactNode } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { ApiProvider } from '../../api/context';
import type { GatewayApi } from '../../api/endpoints';
import type { FirmwareInfo, UploadResult } from '../../api/types';
import { createGatewayApiStub } from '../../app/task4-test-fixtures';
import { DialogProvider } from '../../components/Dialog';
import { ToastProvider } from '../../components/Toast';
import { I18nProvider } from '../../i18n/I18nProvider';
import { FirmwarePage } from './FirmwarePage';

const INFO: FirmwareInfo = {
  version: '1.4.2',
  build_date: '2026-07-02',
  idf_version: 'v5.5',
  running_partition: 'ota_0',
  next_partition: 'ota_1',
  app_size: 0x2c0000,
};

function Providers({ api, children }: { api: GatewayApi; children: ReactNode }) {
  return <ApiProvider api={api}><I18nProvider initialLanguage="en"><ToastProvider durationMs={60_000}><DialogProvider>{children}</DialogProvider></ToastProvider></I18nProvider></ApiProvider>;
}

function apiFor(overrides: Partial<GatewayApi> = {}): GatewayApi {
  return createGatewayApiStub({
    firmware: vi.fn(async () => INFO),
    firmwareUpload: vi.fn(async () => ({ ok: true, version: '1.5.0' })),
    restart: vi.fn(async () => ({ restarting: true })),
    ...overrides,
  });
}

function selectedFile(name: string, size = 16): File {
  const file = new File([new Uint8Array(size)], name);
  Object.defineProperty(file, 'arrayBuffer', {
    configurable: true,
    value: vi.fn(async () => new Uint8Array(size).buffer),
  });
  return file;
}

function renderPage(api = apiFor()) {
  return render(<Providers api={api}><FirmwarePage /></Providers>);
}

function deferred<T>() {
  let resolve!: (value: T) => void;
  let reject!: (error: unknown) => void;
  const promise = new Promise<T>((nextResolve, nextReject) => {
    resolve = nextResolve;
    reject = nextReject;
  });
  return { promise, resolve, reject };
}

describe('FirmwarePage', () => {
  afterEach(() => { cleanup(); vi.restoreAllMocks(); });

  it('只接受一个不超过分区容量的 .bin，并在卸载重进后清除选择', async () => {
    const { unmount } = renderPage();
    await screen.findByText('v1.4.2');
    const input = screen.getByTestId('upload-input');
    fireEvent.change(input, { target: { files: [selectedFile('wrong.txt')] } });
    expect(screen.queryByText('wrong.txt')).not.toBeInTheDocument();
    fireEvent.change(input, { target: { files: [selectedFile('too-large.bin', INFO.app_size + 1)] } });
    expect(screen.getByRole('alert')).toHaveTextContent('exceeds');
    fireEvent.change(input, { target: { files: [selectedFile('first.bin'), selectedFile('second.bin')] } });
    expect(screen.getByText('first.bin')).toBeInTheDocument();
    expect(screen.queryByText('second.bin')).not.toBeInTheDocument();
    unmount();
    renderPage();
    await screen.findByText('v1.4.2');
    expect(screen.getByText('No firmware selected')).toBeInTheDocument();
    expect(screen.queryByText('first.bin')).not.toBeInTheDocument();
  });

  it('确认刷写影响后上传并显示 XHR 进度，上传成功再确认重启', async () => {
    let onProgress: ((fraction: number) => void) | undefined;
    let resolveUpload: ((result: UploadResult) => void) | undefined;
    const firmwareUpload = vi.fn((_data: ArrayBuffer, progress: (fraction: number) => void) => {
      onProgress = progress;
      return new Promise<UploadResult>((resolve) => { resolveUpload = resolve; });
    });
    const restart = vi.fn(async () => ({ restarting: true }));
    const user = userEvent.setup();
    renderPage(apiFor({ firmwareUpload, restart }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('gd6.bin')] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    const impact = screen.getByRole('dialog');
    expect(impact).toHaveTextContent('interrupt LoRa forwarding');
    expect(firmwareUpload).not.toHaveBeenCalled();
    await user.click(within(impact).getByRole('button', { name: 'Upload and activate' }));
    await waitFor(() => expect(firmwareUpload).toHaveBeenCalledOnce());
    act(() => onProgress?.(0.62));
    expect(screen.getByRole('progressbar', { name: 'Firmware upload progress' })).toHaveAttribute('aria-valuenow', '62');
    expect(screen.getByText('62%')).toBeInTheDocument();
    await act(async () => { resolveUpload?.({ ok: true, version: '1.5.0' }); await Promise.resolve(); });
    const restartDialog = await screen.findByRole('dialog');
    expect(restartDialog).toHaveTextContent('Firmware uploaded');
    expect(restart).not.toHaveBeenCalled();
    await user.click(within(restartDialog).getByRole('button', { name: 'Restart now' }));
    await waitFor(() => expect(restart).toHaveBeenCalledWith('system'));
  });

  it('上传失败绝不重启，并允许修正后重新提交', async () => {
    const firmwareUpload = vi.fn()
      .mockRejectedValueOnce(new Error('invalid image'))
      .mockResolvedValueOnce({ ok: true, version: '1.5.0' });
    const restart = vi.fn();
    const user = userEvent.setup();
    renderPage(apiFor({ firmwareUpload, restart }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('gd6.bin')] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    expect(await screen.findByText('invalid image', { selector: '.firmware-error' })).toBeInTheDocument();
    expect(restart).not.toHaveBeenCalled();
    expect(screen.getByRole('button', { name: 'Upload firmware' })).toBeEnabled();
  });

  it('重启失败与已成功上传分别反馈，且不会把升级误报为完整成功', async () => {
    const restart = vi.fn(async () => { throw new Error('restart endpoint unavailable'); });
    const user = userEvent.setup();
    renderPage(apiFor({ restart }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('gd6.bin')] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    const restartDialog = await screen.findByRole('dialog');
    await user.click(within(restartDialog).getByRole('button', { name: 'Restart now' }));
    await waitFor(() => expect(screen.getByText('Firmware uploaded successfully')).toBeInTheDocument());
    const error = screen.getByRole('alert');
    expect(error).toHaveTextContent('Restart failed');
    expect(error).toHaveTextContent('restart endpoint unavailable');
    expect(screen.queryByText('Upgrade complete')).not.toBeInTheDocument();
  });

  it('防止重复提交，卸载后不调用 restart 或产生迟到副作用', async () => {
    let resolveUpload: ((result: UploadResult) => void) | undefined;
    let signal: AbortSignal | undefined;
    const firmwareUpload = vi.fn((_data: ArrayBuffer, _progress: (fraction: number) => void, nextSignal?: AbortSignal) => {
      signal = nextSignal;
      return new Promise<UploadResult>((resolve) => { resolveUpload = resolve; });
    });
    const restart = vi.fn();
    const user = userEvent.setup();
    const view = renderPage(apiFor({ firmwareUpload, restart }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('gd6.bin')] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    expect(screen.getByRole('button', { name: 'Uploading firmware' })).toBeDisabled();
    fireEvent.click(screen.getByRole('button', { name: 'Uploading firmware' }));
    expect(firmwareUpload).toHaveBeenCalledOnce();
    expect(signal?.aborted).toBe(false);
    view.unmount();
    expect(signal?.aborted).toBe(true);
    await act(async () => { resolveUpload?.({ ok: true }); await Promise.resolve(); });
    expect(restart).not.toHaveBeenCalled();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
  });

  it('不可识别的失败值使用当前语言的通用错误，而不是硬编码英文', async () => {
    const user = userEvent.setup();
    renderPage(apiFor({ firmwareUpload: vi.fn(async () => { throw {}; }) }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('gd6.bin')] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    expect(await screen.findByText('This content could not be loaded.', { selector: '.firmware-error' })).toBeInTheDocument();
  });

  it('arrayBuffer 延迟完成且页面已卸载时不启动 XHR，并安全消费迟到拒绝', async () => {
    const bytes = deferred<ArrayBuffer>();
    const file = selectedFile('slow.bin');
    const arrayBuffer = vi.fn(() => bytes.promise);
    Object.defineProperty(file, 'arrayBuffer', { configurable: true, value: arrayBuffer });
    const firmwareUpload = vi.fn();
    const user = userEvent.setup();
    const view = renderPage(apiFor({ firmwareUpload }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [file] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    await waitFor(() => expect(arrayBuffer).toHaveBeenCalledOnce());
    view.unmount();
    await act(async () => { bytes.resolve(new Uint8Array([1]).buffer); await Promise.resolve(); });
    expect(firmwareUpload).not.toHaveBeenCalled();

    const rejected = deferred<ArrayBuffer>();
    const rejectedFile = selectedFile('reject.bin');
    const rejectedArrayBuffer = vi.fn(() => rejected.promise);
    Object.defineProperty(rejectedFile, 'arrayBuffer', { configurable: true, value: rejectedArrayBuffer });
    const secondView = renderPage(apiFor({ firmwareUpload }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [rejectedFile] } });
    fireEvent.click(screen.getByRole('button', { name: 'Upload firmware' }));
    fireEvent.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    await waitFor(() => expect(rejectedArrayBuffer).toHaveBeenCalledOnce());
    secondView.unmount();
    await act(async () => { rejected.reject(new Error('late read failure')); await Promise.resolve(); });
    expect(firmwareUpload).not.toHaveBeenCalled();
  });

  it('arrayBuffer 读取期间改选新文件会使旧结果过期且不启动上传', async () => {
    const bytes = deferred<ArrayBuffer>();
    const oldFile = selectedFile('old.bin');
    const arrayBuffer = vi.fn(() => bytes.promise);
    Object.defineProperty(oldFile, 'arrayBuffer', { configurable: true, value: arrayBuffer });
    const firmwareUpload = vi.fn();
    const user = userEvent.setup();
    renderPage(apiFor({ firmwareUpload }));
    await screen.findByText('v1.4.2');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [oldFile] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    await waitFor(() => expect(arrayBuffer).toHaveBeenCalledOnce());
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('new.bin')] } });
    await act(async () => { bytes.resolve(new Uint8Array([1]).buffer); await Promise.resolve(); });
    expect(firmwareUpload).not.toHaveBeenCalled();
    expect(screen.getByText('new.bin')).toBeInTheDocument();
  });

  it('每次改选都会清除旧进度、成功/重启状态和错误', async () => {
    let progress: ((fraction: number) => void) | undefined;
    const firmwareUpload = vi.fn()
      .mockImplementationOnce((_data: ArrayBuffer, nextProgress: (fraction: number) => void) => {
        progress = nextProgress;
        return Promise.resolve({ ok: true, version: '1.5.0' });
      })
      .mockImplementationOnce((_data: ArrayBuffer, nextProgress: (fraction: number) => void) => {
        nextProgress(0.41);
        return Promise.reject(new Error('broken image'));
      });
    const user = userEvent.setup();
    renderPage(apiFor({ firmwareUpload }));
    await screen.findByText('v1.4.2');

    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('success.bin')] } });
    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    act(() => progress?.(1));
    const restartDialog = await screen.findByRole('dialog');
    expect(screen.getByRole('progressbar', { name: 'Firmware upload progress' })).toHaveAttribute('aria-valuenow', '100');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('failure.bin')] } });
    expect(screen.queryByRole('progressbar', { name: 'Firmware upload progress' })).not.toBeInTheDocument();
    expect(screen.queryByText('Firmware uploaded', { selector: '.firmware-progress span' })).not.toBeInTheDocument();
    await user.click(within(restartDialog).getByRole('button', { name: 'Cancel' }));

    await user.click(screen.getByRole('button', { name: 'Upload firmware' }));
    await user.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Upload and activate' }));
    expect(await screen.findByText('broken image', { selector: '.firmware-error' })).toBeInTheDocument();
    expect(screen.getByRole('progressbar', { name: 'Firmware upload progress' })).toHaveAttribute('aria-valuenow', '41');
    fireEvent.change(screen.getByTestId('upload-input'), { target: { files: [selectedFile('fresh.bin')] } });
    expect(screen.queryByText('broken image', { selector: '.firmware-error' })).not.toBeInTheDocument();
    expect(screen.queryByRole('progressbar', { name: 'Firmware upload progress' })).not.toBeInTheDocument();
    expect(screen.getByText('fresh.bin')).toBeInTheDocument();
  });

  it('点击或拖放错误扩展名时显示本地化错误，随后有效选择会清除错误且不误上传', async () => {
    const firmwareUpload = vi.fn();
    renderPage(apiFor({ firmwareUpload }));
    await screen.findByText('v1.4.2');
    const input = screen.getByTestId('upload-input');
    fireEvent.change(input, { target: { files: [selectedFile('wrong.txt')] } });
    expect(screen.getByRole('alert')).toHaveTextContent('Only .bin firmware files are accepted');
    const zone = screen.getByRole('button', { name: 'Choose a firmware .bin file' });
    fireEvent.drop(zone, { dataTransfer: { files: [selectedFile('drop.txt')] } });
    expect(screen.getByRole('alert')).toHaveTextContent('Only .bin firmware files are accepted');
    expect(firmwareUpload).not.toHaveBeenCalled();

    fireEvent.change(input, { target: { files: [selectedFile('valid.bin')] } });
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.getByText('valid.bin')).toBeInTheDocument();
  });
});
