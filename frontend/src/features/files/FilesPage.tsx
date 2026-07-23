import { useEffect, useRef, useState } from 'react';

import { useApi } from '../../api/context';
import type { FileSystemState } from '../../api/types';
import { AsyncState } from '../../components/AsyncState';
import { useConfirm } from '../../components/Dialog';
import { Card, Field } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { UploadZone } from '../../components/UploadZone';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import type { TranslationKey } from '../../i18n/catalog';
import { useI18n } from '../../i18n/I18nProvider';
import {
  buildUploadItems,
  type UploadItem,
  type UploadTargetError,
} from './model';

const LOAD_TIMEOUT_MS = 10_000;

const ERROR_KEYS: Readonly<Record<UploadTargetError, TranslationKey>> = {
  empty: 'files.error.emptyTarget',
  'empty-file': 'files.error.emptyFile',
  'file-too-large': 'files.error.fileTooLarge',
  'path-too-long': 'files.error.pathTooLong',
  'invalid-path': 'files.error.invalidPath',
  'invalid-character': 'files.error.invalidCharacter',
  'duplicate-target': 'files.error.duplicateTarget',
};

function formatBytes(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
  return `${(bytes / 1024 / 1024).toFixed(2)} MiB`;
}

function errorDetail(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

function isUploadCandidate(item: UploadItem): boolean {
  return item.status === 'ready' || (item.status === 'failed' && item.errorKind === 'runtime');
}

function raceWithAbort<T>(operation: Promise<T>, signal: AbortSignal): Promise<T> {
  return new Promise<T>((resolve, reject) => {
    const abort = () => reject(new DOMException('Aborted', 'AbortError'));
    if (signal.aborted) {
      abort();
      return;
    }
    signal.addEventListener('abort', abort, { once: true });
    operation.then(resolve, reject).finally(() => signal.removeEventListener('abort', abort));
  });
}

export function FilesPage() {
  const api = useApi();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const { t } = useI18n();
  const mountedRef = useRef(false);
  const runRef = useRef(0);
  const requestRef = useRef<AbortController | null>(null);
  const [prefix, setPrefix] = useState('web/');
  const [items, setItems] = useState<UploadItem[]>([]);
  const [busy, setBusy] = useState(false);
  const [summary, setSummary] = useState<{ succeeded: number; failed: number } | null>(null);
  const resource = useAsyncResource<FileSystemState>(
    (signal) => api.fsList(signal),
    { timeoutMs: LOAD_TIMEOUT_MS },
  );

  useEffect(() => {
    mountedRef.current = true;
    return () => {
      mountedRef.current = false;
      runRef.current += 1;
      requestRef.current?.abort();
      requestRef.current = null;
    };
  }, []);

  const replaceItem = (id: string, update: Partial<UploadItem>) => {
    setItems((current) => current.map((item) => item.id === id ? { ...item, ...update } : item));
  };

  const selectFiles = (files: File[]) => {
    if (busy) return;
    setItems(buildUploadItems(files, prefix));
    setSummary(null);
  };

  const updatePrefix = (next: string) => {
    if (busy) return;
    setPrefix(next);
    setItems((current) => current.length > 0 ? buildUploadItems(current.map((item) => item.file), next) : current);
    setSummary(null);
  };

  const upload = async () => {
    if (busy || items.length === 0) return;
    const candidates = items.filter(isUploadCandidate);
    if (candidates.length === 0) return;
    if (candidates.some((item) => item.target.startsWith('web/'))) {
      const accepted = await confirm({
        title: t('files.webConfirmTitle'),
        message: t('files.webConfirmMessage'),
        confirmLabel: t('files.webConfirmAction'),
        kind: 'danger',
      });
      if (!accepted || !mountedRef.current) return;
    }

    const run = ++runRef.current;
    setBusy(true);
    setSummary(null);
    const finalStatuses = new Map(items.map((item) => [item.id, item.status]));
    for (const item of candidates) {
      if (run !== runRef.current || !mountedRef.current) return;
      replaceItem(item.id, { status: 'uploading', progress: 0, error: null, errorKind: null });
      const controller = new AbortController();
      requestRef.current = controller;
      try {
        const data = await item.file.arrayBuffer();
        if (run !== runRef.current || !mountedRef.current) return;
        const result = await raceWithAbort(
          api.fsUpload(item.target, data, (fraction) => {
            if (run === runRef.current && mountedRef.current && !controller.signal.aborted) {
              replaceItem(item.id, { progress: Math.round(fraction * 100) });
            }
          }, controller.signal),
          controller.signal,
        );
        if (run !== runRef.current || !mountedRef.current) return;
        if (!result.ok) throw new Error(t('files.error.uploadRejected'));
        finalStatuses.set(item.id, 'done');
        replaceItem(item.id, { status: 'done', progress: 100, error: null, errorKind: null });
      } catch (error: unknown) {
        if (run !== runRef.current || !mountedRef.current) return;
        finalStatuses.set(item.id, 'failed');
        replaceItem(item.id, {
          status: 'failed',
          error: errorDetail(error) ?? t('async.error.message'),
          errorKind: 'runtime',
        });
      } finally {
        if (requestRef.current === controller) requestRef.current = null;
      }
    }
    if (run !== runRef.current || !mountedRef.current) return;
    const succeeded = Array.from(finalStatuses.values()).filter((status) => status === 'done').length;
    const failed = items.length - succeeded;
    setBusy(false);
    setSummary({ succeeded, failed });
    resource.retry();
    pushToast({
      kind: failed === 0 ? 'success' : succeeded === 0 ? 'error' : 'info',
      title: failed === 0 ? t('files.uploadComplete') : t('files.uploadPartial'),
      message: `${succeeded} ${t('files.succeeded')} · ${failed} ${t('files.failed')}`,
    });
  };

  const itemError = (item: UploadItem) => {
    if (!item.error) return null;
    return item.errorKind === 'validation'
      ? t(ERROR_KEYS[item.error as UploadTargetError])
      : item.error;
  };
  const readyCount = items.filter(isUploadCandidate).length;

  return (
    <div className="files-page">
      <h1 className="page-heading">{t('files.pageTitle')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('files.intro')}</span></div>
      <div className="gd-split even upload-layout">
        <Card
          title={<span className="card-title-content"><Icon name="file" />{t('files.storageTitle')}</span>}
          actions={<button type="button" className="wc-btn ghost sm" onClick={resource.retry}><Icon name="refresh" />{t('common.actions.refresh')}</button>}
        >
          <AsyncState state={resource}>
            {(state) => {
              const percent = state.total > 0 ? Math.round((state.used / state.total) * 100) : 0;
              const files = [...state.files].sort((left, right) => left.path.localeCompare(right.path));
              return (
                <>
                  <div className="storage-meter">
                    <div><span>{t('files.used')} {formatBytes(state.used)} / {formatBytes(state.total)}</span><strong>{percent}%</strong></div>
                    <div className="gd-prog" role="progressbar" aria-label={t('files.storageUsage')} aria-valuemin={0} aria-valuemax={100} aria-valuenow={percent}><i style={{ width: `${percent}%` }} /></div>
                    <div><span>{t('files.free')}</span><strong>{formatBytes(state.free)}</strong></div>
                  </div>
                  <p className="field-hint files-table-hint">{t('files.clickHint')}</p>
                  {files.length === 0 ? (
                    <div className="gd-empty" role="status">{t('files.empty')}</div>
                  ) : (
                    <div className="gd-scroll-x">
                      <table className="wc-table files-table">
                        <thead><tr><th>{t('files.path')}</th><th>{t('files.size')}</th></tr></thead>
                        <tbody>{files.map((file) => {
                          const slash = file.path.lastIndexOf('/');
                          const directory = slash >= 0 ? file.path.slice(0, slash + 1) : '';
                          return (
                            <tr key={file.path}>
                              <td><button type="button" className="file-path-button mono" aria-label={directory ? `${t('files.useDirectory')} ${directory}` : t('files.useRoot')} onClick={() => updatePrefix(directory)}>{file.path}</button></td>
                              <td className="mono file-size">{formatBytes(file.size)}</td>
                            </tr>
                          );
                        })}</tbody>
                      </table>
                    </div>
                  )}
                </>
              );
            }}
          </AsyncState>
        </Card>

        <Card title={<span className="card-title-content"><Icon name="file" />{t('files.uploadTitle')}</span>}>
          <Field id="files-prefix" label={t('files.targetDirectory')} hint={t('files.targetHint')}>
            <input className="wc-input" value={prefix} disabled={busy} onChange={(event) => updatePrefix(event.currentTarget.value)} />
          </Field>
          <UploadZone
            multiple
            disabled={busy}
            label={t('files.dropLabel')}
            hint={t('files.dropHint')}
            onFiles={selectFiles}
          />
          {items.length > 0 ? (
            <div className="upload-items" role="list" aria-label={t('files.selectedFiles')}>
              {items.map((item) => {
                const detail = itemError(item);
                const status = item.status === 'ready' ? t('files.statusReady')
                  : item.status === 'uploading' ? `${item.progress}%`
                  : item.status === 'done' ? t('files.statusDone')
                  : detail ?? t('files.statusFailed');
                return (
                  <div className={`upload-item upload-item-${item.status}`} role="listitem" key={item.id}>
                    <div><strong className="mono">{item.target}</strong><span>{formatBytes(item.file.size)}</span></div>
                    {item.status === 'uploading' ? <div className="gd-prog" role="progressbar" aria-label={`${item.target} ${t('files.progress')}`} aria-valuemin={0} aria-valuemax={100} aria-valuenow={item.progress}><i style={{ width: `${item.progress}%` }} /></div> : null}
                    <span
                      data-upload-status
                      className="upload-item-status"
                      role={item.status === 'uploading' ? undefined : 'status'}
                      aria-live={item.status === 'uploading' ? undefined : 'polite'}
                      aria-atomic={item.status === 'uploading' ? undefined : true}
                      aria-label={item.status === 'uploading' ? undefined : `${t('files.itemStatus')} ${item.target}`}
                      aria-hidden={item.status === 'uploading' ? true : undefined}
                    >{status}</span>
                  </div>
                );
              })}
              <button type="button" className="wc-btn primary upload-submit" disabled={busy || readyCount === 0} onClick={() => void upload()}>
                {busy ? t('files.uploading') : t('files.uploadAction')}
              </button>
              <p className="field-hint">{t('files.atomicHint')}</p>
            </div>
          ) : null}
          {summary ? <p className="upload-summary" role="status" aria-label={t('files.summary')}>{summary.succeeded} {t('files.succeeded')} · {summary.failed} {t('files.failed')}</p> : null}
        </Card>
      </div>
    </div>
  );
}
