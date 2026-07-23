import { useState, type ReactNode } from 'react';

import { useApi } from '../../api/context';
import type { CellularConfig, CellularStatus, CellularUpdate } from '../../api/types';
import { Card, Field, StatusPill, Switch } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource, type AsyncResourceState } from '../../hooks/useAsyncResource';
import { usePolling } from '../../hooks/usePolling';
import { useI18n } from '../../i18n/I18nProvider';
import { cellularRegistrationKey, cellularSimKey } from '../netstatus/cellularPresentation';

const STATUS_TIMEOUT_MS = 4_000;

interface CellularForm {
  enabled: boolean;
  apn: string;
  username: string;
  password: string;
  pin: string;
  priority: 'primary' | 'backup';
}

interface CellularErrors {
  apn?: string;
  pin?: string;
}

type ModemState =
  | { status: 'loading' }
  | { status: 'empty' }
  | { status: 'success'; data: CellularStatus }
  | { status: 'timeout' }
  | { status: 'error'; error: unknown };

class ModemStatusTimeoutError extends Error {}

function loadModemStatus(
  signal: AbortSignal,
  load: (signal: AbortSignal) => Promise<CellularStatus>,
): Promise<CellularStatus> {
  return new Promise<CellularStatus>((resolve, reject) => {
    const controller = new AbortController();
    let settled = false;
    const finish = (complete: () => void) => {
      if (settled) return;
      settled = true;
      window.clearTimeout(timeout);
      signal.removeEventListener('abort', abort);
      complete();
    };
    const abort = () => {
      controller.abort();
      finish(() => reject(new DOMException('Aborted', 'AbortError')));
    };
    const timeout = window.setTimeout(() => {
      controller.abort();
      finish(() => reject(new ModemStatusTimeoutError()));
    }, STATUS_TIMEOUT_MS);

    if (signal.aborted) {
      abort();
      return;
    }
    signal.addEventListener('abort', abort, { once: true });
    void load(controller.signal).then(
      (data) => finish(() => resolve(data)),
      (error: unknown) => finish(() => reject(error)),
    );
  });
}

function errorDetail(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

function ConfigResource<T>({ state, children }: { state: AsyncResourceState<T>; children: (data: T) => ReactNode }) {
  const { t } = useI18n();
  if (state.status === 'success') return <>{children(state.data)}</>;
  if (state.status === 'loading') return <div className="async-state" role="status">{t('async.loading')}</div>;
  if (state.status === 'empty') return <div className="async-state" role="status"><h3>{t('async.empty.title')}</h3><p>{t('async.empty.message')}</p></div>;
  const detail = state.status === 'error' ? errorDetail(state.error) : null;
  return (
    <div className="async-state" role="alert">
      <h3>{t(state.status === 'timeout' ? 'async.timeout.title' : 'async.error.title')}</h3>
      <p>{t(state.status === 'timeout' ? 'async.timeout.message' : 'async.error.message')}</p>
      {detail ? <details className="technical-details"><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}
      <button type="button" onClick={state.retry}>{t('common.actions.retry')}</button>
    </div>
  );
}

function ModemStatus() {
  const api = useApi();
  const { t } = useI18n();
  const { pushToast } = useToast();
  const [state, setState] = useState<ModemState>({ status: 'loading' });
  const { refresh } = usePolling((signal) => loadModemStatus(signal, (requestSignal) => api.cellularStatus(requestSignal)), {
    intervalMs: 5_000,
    onData: (data) => setState(data ? { status: 'success', data } : { status: 'empty' }),
    onError: (error) => setState(error instanceof ModemStatusTimeoutError ? { status: 'timeout' } : { status: 'error', error }),
  });

  const copy = async (value: string) => {
    if (!value || !navigator.clipboard?.writeText) {
      pushToast({ kind: 'error', title: t('cellular.copyFailed') });
      return;
    }
    try {
      await navigator.clipboard.writeText(value);
      pushToast({ kind: 'success', title: t('cellular.copySucceeded') });
    } catch {
      pushToast({ kind: 'error', title: t('cellular.copyFailed') });
    }
  };

  const body = () => {
    if (state.status === 'loading') return <div className="gd-empty" role="status">{t('async.loading')}</div>;
    if (state.status === 'empty') {
      return <div className="gd-empty" role="status" aria-label={t('cellular.statusEmptyLabel')}>{t('async.empty.message')}</div>;
    }
    if (state.status === 'timeout') {
      return (
        <div className="async-state compact cellular-status-error" role="alert">
          <h3>{t('async.timeout.title')}</h3>
          <p>{t('async.timeout.message')}</p>
          <button type="button" className="wc-btn ghost sm" onClick={refresh}>{t('cellular.retryStatus')}</button>
        </div>
      );
    }
    if (state.status === 'error') {
      const detail = errorDetail(state.error);
      return (
        <div className="async-state compact cellular-status-error" role="alert">
          <h3>{t('cellular.statusFailed')}</h3>
          <p>{t('async.error.message')}</p>
          {detail ? <details className="technical-details" open><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}
          <button type="button" className="wc-btn ghost sm" onClick={refresh}>{t('cellular.retryStatus')}</button>
        </div>
      );
    }

    const status = state.data;
    if (!status.modem_present) {
      return <div className="gd-empty" role="status" aria-label={t('cellular.statusEmptyLabel')}>{t('cellular.noModem')}</div>;
    }
    if (status.sim_state === 'absent') {
      return <div className="gd-empty" role="status" aria-label={t('cellular.statusEmptyLabel')}>{t('cellular.noSim')}</div>;
    }

    const signalKind = status.signal_bars >= 4 ? 'success' : status.signal_bars >= 2 ? 'warning' : 'error';
    return (
      <>
        <div className="cellular-status-summary">
          <StatusPill kind={status.ppp_connected ? 'success' : 'warning'}>{status.ppp_connected ? t('cellular.pppConnected') : t('cellular.notDialed')}</StatusPill>
          <StatusPill kind={signalKind}>{t('cellular.signal')} {status.signal_bars}/5</StatusPill>
          <StatusPill className="mono">{status.rssi_dbm} dBm · CSQ {status.csq_raw}</StatusPill>
        </div>
        <div className="gd-row"><span className="k">{t('cellular.sim')}</span><span className="v">{t(cellularSimKey(status.sim_state))}</span></div>
        <div className="gd-row"><span className="k">{t('cellular.registration')}</span><span className="v">{t(cellularRegistrationKey(status.reg_state))}</span></div>
        <div className="gd-row"><span className="k">{t('cellular.operator')}</span><span className="v">{status.operator || '—'}</span></div>
        <div className="gd-row"><span className="k">{t('cellular.accessTech')}</span><span className="v">{status.access_tech === 'unknown' ? t('common.unknown') : status.access_tech || '—'}</span></div>
        <div className="gd-row"><span className="k">{t('cellular.activeApn')}</span><span className="v">{status.apn_active || '—'}</span></div>
        <div className="gd-row"><span className="k">{t('cellular.dialIp')}</span><span className="v">{status.ip || '—'}</span></div>
        <div className="gd-row"><span className="k">{t('cellular.gateway')}</span><span className="v">{status.gateway || '—'}</span></div>
        <div className="gd-row"><span className="k">IMEI</span><span className="v">{status.imei || '—'}</span></div>
        <div className="gd-row"><span className="k">ICCID</span><span className="v">{status.iccid || '—'}</span></div>
        <div className="cellular-copy-actions">
          <button type="button" className="wc-btn ghost sm" disabled={!status.imei} onClick={() => void copy(status.imei)}><Icon name="copy" />{t('cellular.copyImei')}</button>
          <button type="button" className="wc-btn ghost sm" disabled={!status.iccid} onClick={() => void copy(status.iccid)}><Icon name="copy" />{t('cellular.copyIccid')}</button>
        </div>
      </>
    );
  };

  return (
    <Card title={<span className="card-title-content"><Icon name="cell" />{t('cellular.statusTitle')}</span>} actions={<span className="field-hint">{t('cellular.refreshInterval')}</span>}>
      {body()}
    </Card>
  );
}

function CellularConfiguration({ initialConfig }: { initialConfig: CellularConfig }) {
  const api = useApi();
  const { t } = useI18n();
  const { pushToast } = useToast();
  const [snapshot, setSnapshot] = useState(initialConfig);
  const [form, setForm] = useState<CellularForm>({
    enabled: initialConfig.enabled,
    apn: initialConfig.apn,
    username: initialConfig.username,
    password: '',
    pin: '',
    priority: initialConfig.priority,
  });
  const [errors, setErrors] = useState<CellularErrors>({});
  const [saving, setSaving] = useState(false);

  const update = <K extends keyof CellularForm>(key: K, value: CellularForm[K]) => {
    setForm((current) => ({ ...current, [key]: value }));
    if (key === 'apn' || key === 'pin') setErrors((current) => ({ ...current, [key]: undefined }));
  };

  const save = async () => {
    const nextErrors: CellularErrors = {};
    if (form.enabled && !form.apn.trim()) nextErrors.apn = t('validation.required');
    else if (form.apn && !/^[A-Za-z0-9._-]+$/.test(form.apn)) nextErrors.apn = t('cellular.invalidApn');
    if (form.pin && !/^\d{4,8}$/.test(form.pin)) nextErrors.pin = t('cellular.invalidPin');
    setErrors(nextErrors);
    if (Object.keys(nextErrors).length > 0 || saving) return;

    const body: CellularUpdate = {
      enabled: form.enabled,
      apn: form.apn.trim(),
      username: form.username,
      priority: form.priority,
      ...(form.password ? { password: form.password } : {}),
      ...(form.pin ? { pin: form.pin } : {}),
    };

    setSaving(true);
    try {
      await api.putCellular(body);
      const saved: CellularConfig = {
        enabled: form.enabled,
        apn: form.apn.trim(),
        username: form.username,
        priority: form.priority,
        password_set: snapshot.password_set || Boolean(form.password),
        pin_set: snapshot.pin_set || Boolean(form.pin),
      };
      setSnapshot(saved);
      setForm((current) => ({ ...current, apn: saved.apn, password: '', pin: '' }));
      pushToast({ kind: 'success', title: t('cellular.saved'), message: t('cellular.saveHint') });
    } catch (error) {
      const detail = errorDetail(error);
      pushToast({ kind: 'error', title: t('cellular.saveFailed'), message: detail ?? t('async.error.message') });
    } finally {
      setSaving(false);
    }
  };

  const reset = () => {
    setForm({
      enabled: snapshot.enabled,
      apn: snapshot.apn,
      username: snapshot.username,
      password: '',
      pin: '',
      priority: snapshot.priority,
    });
    setErrors({});
  };

  return (
    <div className="gd-split cellular-layout">
      <Card>
        <div className="cellular-primary-row" data-testid="cellular-primary-row">
          <div className="cellular-switch-setting">
            <Switch label={t('cellular.enabled')} checked={form.enabled} disabled={saving} onChange={(enabled) => update('enabled', enabled)} />
            <small>{t('cellular.enabledDescription')}</small>
          </div>
          <div className="cellular-switch-setting">
            <Switch label={t('cellular.primary')} checked={form.priority === 'primary'} disabled={saving} onChange={(primary) => update('priority', primary ? 'primary' : 'backup')} />
            <small>{t('cellular.primaryDescription')}</small>
          </div>
        </div>

        <hr className="network-divider" />
        <h2 className="wc-sec-title">{t('cellular.dialing')}</h2>
        <div className="wc-form4">
          <Field id="cellular-apn" label={t('cellular.apn')} required={form.enabled} error={errors.apn}>
            <input className="wc-input" maxLength={31} value={form.apn} placeholder="cmnet" disabled={saving} onChange={(event) => update('apn', event.currentTarget.value)} />
          </Field>
          <Field id="cellular-username" label={t('cellular.username')} hint={t('cellular.operatorOptional')}>
            <input className="wc-input" maxLength={31} value={form.username} disabled={saving} onChange={(event) => update('username', event.currentTarget.value)} />
          </Field>
          <Field id="cellular-password" label={t('cellular.password')} hint={snapshot.password_set ? t('wifi.passwordKeep') : t('cellular.operatorOptional')}>
            <input className="wc-input" type="password" maxLength={31} value={form.password} placeholder={snapshot.password_set ? t('wifi.passwordKeep') : ''} disabled={saving} onChange={(event) => update('password', event.currentTarget.value)} />
          </Field>
          <Field id="cellular-pin" label={t('cellular.simPin')} hint={snapshot.pin_set ? t('wifi.passwordKeep') : t('cellular.pinOptional')} error={errors.pin}>
            <input className="wc-input" type="password" inputMode="numeric" maxLength={8} value={form.pin} placeholder={snapshot.pin_set ? t('wifi.passwordKeep') : ''} disabled={saving} onChange={(event) => update('pin', event.currentTarget.value)} />
          </Field>
        </div>

        <div className="wc-callout"><Icon name="info" /><span>{t('cellular.impact')}</span></div>
        <div className="wc-formbar">
          <button type="button" className="wc-btn ghost" disabled={saving} onClick={reset}>{t('common.actions.reset')}</button>
          <button type="button" className="wc-btn primary" disabled={saving} onClick={() => void save()}>{saving ? t('common.state.saving') : t('cellular.saveApply')}</button>
          <span className="field-hint">{t('cellular.saveHint')}</span>
        </div>
      </Card>
      <div className="gd-side"><ModemStatus /></div>
    </div>
  );
}

export function CellularPage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource((signal) => api.getCellular(signal), {
    timeoutMs: 10_000,
    isEmpty: (config) => !config,
  });
  return (
    <div className="network-config-page cellular-page">
      <h1 className="page-heading">{t('network.cellularTitle')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('cellular.intro')}</span></div>
      <ConfigResource state={resource}>{(config) => <CellularConfiguration initialConfig={config} />}</ConfigResource>
    </div>
  );
}
