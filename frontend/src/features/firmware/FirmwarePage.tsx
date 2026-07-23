import { useEffect, useRef, useState } from 'react';

import { useApi } from '../../api/context';
import type { FirmwareInfo } from '../../api/types';
import { AsyncState } from '../../components/AsyncState';
import { useConfirm } from '../../components/Dialog';
import { Card, InfoGrid, InfoItem, StatusPill } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { UploadZone } from '../../components/UploadZone';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import { useI18n } from '../../i18n/I18nProvider';

const OTA_MAX_BYTES = 0x2c0000;
const LOAD_TIMEOUT_MS = 10_000;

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

export function FirmwarePage() {
  const api = useApi();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const { t } = useI18n();
  const mountedRef = useRef(false);
  const runRef = useRef(0);
  const selectionRef = useRef(0);
  const requestRef = useRef<AbortController | null>(null);
  const [file, setFile] = useState<File | null>(null);
  const [selectionError, setSelectionError] = useState<string | null>(null);
  const [uploadError, setUploadError] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const [requestActive, setRequestActive] = useState(false);
  const [progress, setProgress] = useState(0);
  const resource = useAsyncResource<FirmwareInfo>(
    (signal) => api.firmware(signal),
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

  const capacity = resource.status === 'success' ? resource.data.app_size : OTA_MAX_BYTES;
  const selectFile = (files: File[]) => {
    selectionRef.current += 1;
    runRef.current += 1;
    requestRef.current?.abort();
    requestRef.current = null;
    setFile(null);
    setProgress(0);
    setSelectionError(null);
    setUploadError(null);
    setBusy(false);
    setRequestActive(false);
    const next = files[0];
    if (!next) return;
    if (!/\.bin$/i.test(next.name)) {
      setSelectionError(t('firmware.invalidType'));
      return;
    }
    if (next.size <= 0 || next.size > capacity) {
      setSelectionError(t('firmware.invalidSize'));
      return;
    }
    setFile(next);
  };

  const upload = async () => {
    if (!file || busy) return;
    const selected = file;
    const selection = selectionRef.current;
    const accepted = await confirm({
      title: t('firmware.confirmTitle'),
      message: t('firmware.confirmMessage'),
      confirmLabel: t('firmware.confirmAction'),
      kind: 'danger',
    });
    if (!accepted || !mountedRef.current || busy || selection !== selectionRef.current) return;

    const run = ++runRef.current;
    const controller = new AbortController();
    requestRef.current = controller;
    setBusy(true);
    setProgress(0);
    setUploadError(null);
    try {
      const data = await selected.arrayBuffer();
      if (
        run !== runRef.current
        || selection !== selectionRef.current
        || !mountedRef.current
        || controller.signal.aborted
      ) return;
      setRequestActive(true);
      const result = await raceWithAbort(
        api.firmwareUpload(data, (fraction) => {
          if (run === runRef.current && mountedRef.current && !controller.signal.aborted) {
            setProgress(Math.round(fraction * 100));
          }
        }, controller.signal),
        controller.signal,
      );
      if (run !== runRef.current || selection !== selectionRef.current || !mountedRef.current) return;
      if (!result.ok) throw new Error(t('firmware.uploadRejected'));
      setProgress(100);
      setBusy(false);
      setRequestActive(false);
      pushToast({
        kind: 'success',
        title: t('firmware.uploadSucceeded'),
        message: result.version ? `v${result.version}` : selected.name,
      });

      const restartAccepted = await confirm({
        title: t('firmware.restartTitle'),
        message: t('firmware.restartMessage'),
        confirmLabel: t('firmware.restartAction'),
        kind: 'danger',
      });
      if (!restartAccepted || run !== runRef.current || selection !== selectionRef.current || !mountedRef.current) return;
      setBusy(true);
      setRequestActive(true);
      const restartController = new AbortController();
      requestRef.current = restartController;
      try {
        await raceWithAbort(api.restart('system'), restartController.signal);
        if (run !== runRef.current || selection !== selectionRef.current || !mountedRef.current) return;
        pushToast({ kind: 'success', title: t('firmware.upgradeComplete'), message: t('firmware.rebooting') });
        setFile(null);
      } catch (error: unknown) {
        if (run !== runRef.current || selection !== selectionRef.current || !mountedRef.current) return;
        pushToast({ kind: 'error', title: t('firmware.restartFailed'), message: errorDetail(error) ?? t('async.error.message') });
      } finally {
        if (requestRef.current === restartController) requestRef.current = null;
        if (run === runRef.current && mountedRef.current) {
          setBusy(false);
          setRequestActive(false);
        }
      }
    } catch (error: unknown) {
      if (run !== runRef.current || selection !== selectionRef.current || !mountedRef.current) return;
      const detail = errorDetail(error) ?? t('async.error.message');
      setUploadError(detail);
      setBusy(false);
      setRequestActive(false);
      pushToast({ kind: 'error', title: t('firmware.uploadFailed'), message: detail });
    } finally {
      if (requestRef.current === controller) requestRef.current = null;
    }
  };

  return (
    <div className="firmware-page">
      <h1 className="page-heading">{t('firmware.pageTitle')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('firmware.intro')}</span></div>
      <div className="gd-split firmware-layout">
        <Card title={<span className="card-title-content"><Icon name="firmware" />{t('firmware.uploadTitle')}</span>}>
          <UploadZone
            disabled={requestActive}
            label={t('firmware.dropLabel')}
            hint={t('firmware.dropHint')}
            onFiles={selectFile}
          />
          {selectionError ? <p className="firmware-error" role="alert">{selectionError}</p> : null}
          <div className="firmware-selection">
            <div><span>{t('firmware.selected')}</span><strong className="mono">{file ? file.name : t('firmware.noneSelected')}</strong>{file ? <small>{formatBytes(file.size)}</small> : null}</div>
            <div><span>{t('firmware.target')}</span><StatusPill>{resource.status === 'success' ? resource.data.next_partition : t('firmware.standby')}</StatusPill></div>
            <button type="button" className="wc-btn primary" disabled={!file || busy} aria-label={busy ? t('firmware.uploadingAction') : t('firmware.uploadAction')} onClick={() => void upload()}>{busy ? t('firmware.uploading') : t('firmware.uploadAction')}</button>
          </div>
          {(busy || progress > 0) ? (
            <div className="firmware-progress">
              <div><span>{busy ? t('firmware.uploading') : t('firmware.uploaded')}</span><strong>{progress}%</strong></div>
              <div className="gd-prog" role="progressbar" aria-label={t('firmware.progress')} aria-valuemin={0} aria-valuemax={100} aria-valuenow={progress}><i style={{ width: `${progress}%` }} /></div>
              <p>{t('firmware.powerWarning')}</p>
            </div>
          ) : null}
          {uploadError ? <p className="firmware-error" role="alert">{uploadError}</p> : null}
          <div className="wc-callout warn firmware-warning"><Icon name="alert" /><span><strong>{t('firmware.warningTitle')}</strong> {t('firmware.warningMessage')}</span></div>
        </Card>

        <div className="gd-side">
          <Card title={<span className="card-title-content"><Icon name="firmware" />{t('firmware.currentTitle')}</span>} actions={<button type="button" className="wc-btn ghost sm" onClick={resource.retry}><Icon name="refresh" />{t('common.actions.refresh')}</button>}>
            <AsyncState state={resource}>
              {(info) => <InfoGrid className="firmware-info"><InfoItem label={t('firmware.version')} value={info.version ? `v${info.version}` : '—'} /><InfoItem label={t('firmware.buildDate')} value={info.build_date || '—'} /><InfoItem label="ESP-IDF" value={info.idf_version || '—'} /><InfoItem label={t('firmware.runningPartition')} value={info.running_partition || '—'} /><InfoItem label={t('firmware.nextPartition')} value={info.next_partition || '—'} /><InfoItem label={t('firmware.capacity')} value={formatBytes(info.app_size)} /></InfoGrid>}
            </AsyncState>
          </Card>
          <Card title={<span className="card-title-content"><Icon name="info" />{t('firmware.processTitle')}</span>}>
            <ol className="firmware-steps"><li>{t('firmware.stepUpload')}</li><li>{t('firmware.stepVerify')}</li><li>{t('firmware.stepActivate')}</li><li>{t('firmware.stepRestart')}</li><li>{t('firmware.stepFallback')}</li></ol>
          </Card>
        </div>
      </div>
    </div>
  );
}
