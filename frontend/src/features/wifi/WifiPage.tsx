import { useState, type ReactNode } from 'react';

import { useApi } from '../../api/context';
import type { WifiConfig, WifiNetwork, WifiUpdate } from '../../api/types';
import { useGatewayStatus } from '../../app/StatusProvider';
import { useConfirm } from '../../components/Dialog';
import { Card, Field, StatusPill, Switch } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource, type AsyncResourceState } from '../../hooks/useAsyncResource';
import { useI18n } from '../../i18n/I18nProvider';
import { SharedGatewayStatus } from '../network/SharedGatewayStatus';
import { recommendedSsid } from '../network/validation';

type WifiMode = 'ap' | 'sta';
type WifiErrorKey = 'ssid' | 'password' | 'staSsid' | 'staPassword';
type WifiErrors = Partial<Record<WifiErrorKey, string>>;

interface WifiForm {
  enabled: boolean;
  ssid: string;
  password: string;
  channel: number;
  maxConnections: number;
  staSsid: string;
  staPassword: string;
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

function signalBars(rssi: number) {
  const active = rssi > -55 ? 4 : rssi > -65 ? 3 : rssi > -75 ? 2 : 1;
  return (
    <span className="gd-bars" aria-hidden="true">
      {[1, 2, 3, 4].map((bar) => <i key={bar} className={bar <= active ? 'on' : ''} style={{ height: 3 + bar * 2 }} />)}
    </span>
  );
}

function WifiConfiguration({ initialConfig }: { initialConfig: WifiConfig }) {
  const api = useApi();
  const { status } = useGatewayStatus();
  const { t } = useI18n();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const [snapshot, setSnapshot] = useState(initialConfig);
  const [mode, setModeState] = useState<WifiMode>(initialConfig.sta.enabled ? 'sta' : 'ap');
  const [form, setForm] = useState<WifiForm>({
    enabled: initialConfig.enabled,
    ssid: initialConfig.ssid,
    password: '',
    channel: initialConfig.channel,
    maxConnections: initialConfig.max_connections,
    staSsid: initialConfig.sta.ssid,
    staPassword: '',
  });
  const [errors, setErrors] = useState<WifiErrors>({});
  const [saving, setSaving] = useState(false);
  const [scanStarted, setScanStarted] = useState(false);

  const scanState = useAsyncResource(
    async (signal) => {
      const response = await api.wifiScan(signal);
      return [...(response.networks ?? [])].sort((left, right) => right.rssi - left.rssi);
    },
    { enabled: mode === 'sta' && scanStarted, isEmpty: (networks) => networks.length === 0, timeoutMs: 15_000 },
  );

  const recommendation = recommendedSsid(status?.lora.gateway_id ?? '');
  const factorySsid = form.ssid === 'LGW-Config' && recommendation;
  const staStatus = status?.wifi_ap;

  const setMode = (next: WifiMode) => {
    setModeState(next);
    if (next === 'ap') setScanStarted(false);
  };

  const update = <K extends keyof WifiForm>(key: K, value: WifiForm[K]) => {
    setForm((current) => ({ ...current, [key]: value }));
    const errorKey: Partial<Record<keyof WifiForm, WifiErrorKey>> = {
      ssid: 'ssid',
      password: 'password',
      staSsid: 'staSsid',
      staPassword: 'staPassword',
    };
    const keyToClear = errorKey[key];
    if (keyToClear) setErrors((current) => ({ ...current, [keyToClear]: undefined }));
  };

  const beginScan = () => {
    if (!scanStarted) setScanStarted(true);
    else scanState.retry();
  };

  const join = (network: WifiNetwork) => {
    setMode('sta');
    update('staSsid', network.ssid);
    pushToast({ kind: 'info', title: t('wifi.joined'), message: t('wifi.joinedMessage') });
  };

  const fillRecommendation = () => {
    if (!recommendation) return;
    setMode('ap');
    update('ssid', recommendation);
    pushToast({ kind: 'info', title: t('wifi.recommendedFilled'), message: recommendation });
  };

  const validate = (): WifiErrors => {
    const next: WifiErrors = {};
    if (!form.ssid.trim()) next.ssid = t('wifi.hotspotSsidRequired');
    if (form.password && form.password.length < 8) next.password = t('validation.passwordTooShort');
    if (mode === 'sta' && !form.staSsid.trim()) next.staSsid = t('wifi.uplinkSsidRequired');
    if (form.staPassword && form.staPassword.length < 8) next.staPassword = t('validation.passwordTooShort');
    return next;
  };

  const save = async () => {
    const nextErrors = validate();
    setErrors(nextErrors);
    if (Object.keys(nextErrors).length > 0) return;

    if (!form.enabled && snapshot.enabled) {
      const accepted = await confirm({
        title: t('wifi.disableTitle'),
        message: t('wifi.disableMessage'),
        confirmLabel: t('wifi.disableAction'),
        kind: 'danger',
      });
      if (!accepted) return;
    }

    const sta: NonNullable<WifiUpdate['sta']> = {
      enabled: mode === 'sta',
      ssid: form.staSsid,
      ...(form.staPassword ? { password: form.staPassword } : {}),
    };
    const body: WifiUpdate = {
      enabled: form.enabled,
      ssid: form.ssid,
      channel: form.channel,
      max_connections: form.maxConnections,
      sta,
      ...(form.password ? { password: form.password } : {}),
    };

    setSaving(true);
    try {
      await api.putWifi(body);
      const saved: WifiConfig = {
        enabled: form.enabled,
        ssid: form.ssid,
        channel: form.channel,
        max_connections: form.maxConnections,
        password_set: snapshot.password_set || Boolean(form.password),
        sta: {
          enabled: mode === 'sta',
          ssid: form.staSsid,
          password_set: snapshot.sta.password_set || Boolean(form.staPassword),
        },
      };
      setSnapshot(saved);
      setForm((current) => ({ ...current, password: '', staPassword: '' }));
      pushToast({ kind: 'success', title: t('wifi.saved'), message: t('wifi.saveHint') });
    } catch (error: unknown) {
      const detail = errorDetail(error);
      pushToast({
        kind: 'error',
        title: t('wifi.saveFailed'),
        message: detail ? <><span>{t('async.error.message')}</span><span className="toast-technical-detail">{t('async.technicalDetails')}: {detail}</span></> : t('async.error.message'),
      });
    } finally {
      setSaving(false);
    }
  };

  const reset = () => {
    setModeState(snapshot.sta.enabled ? 'sta' : 'ap');
    setForm({
      enabled: snapshot.enabled,
      ssid: snapshot.ssid,
      password: '',
      channel: snapshot.channel,
      maxConnections: snapshot.max_connections,
      staSsid: snapshot.sta.ssid,
      staPassword: '',
    });
    setErrors({});
    setScanStarted(false);
  };

  const scanContent = () => {
    if (mode !== 'sta') return <div className="gd-empty">{t('wifi.scanClientOnly')}</div>;
    if (!scanStarted) return <div className="gd-empty">{t('wifi.scanInitial')}</div>;
    if (scanState.status === 'loading') return <div className="async-state compact" role="status">{t('wifi.scanning')}</div>;
    if (scanState.status === 'empty') return <div className="gd-empty">{t('wifi.scanEmpty')}</div>;
    if (scanState.status === 'error' || scanState.status === 'timeout') {
      const detail = scanState.status === 'error' ? errorDetail(scanState.error) : null;
      return (
        <div className="async-state compact" role="alert">
          <h3>{t('wifi.scanFailed')}</h3>
          <p>{scanState.status === 'timeout' ? t('async.timeout.message') : t('async.error.message')}</p>
          {detail ? <details className="technical-details"><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}
          <button type="button" disabled={saving} onClick={scanState.retry}>{t('wifi.retryScan')}</button>
        </div>
      );
    }
    return (
      <div className="gd-scroll-x">
        <table className="wc-table">
          <thead><tr><th>SSID</th><th>{t('wifi.signal')}</th><th>{t('wifi.channel')}</th><th>{t('wifi.security')}</th><th><span className="visually-hidden">{t('wifi.join')}</span></th></tr></thead>
          <tbody>
            {scanState.data.map((network) => (
              <tr key={`${network.ssid}-${network.channel}`}>
                <td className="wifi-network-ssid">{network.ssid || t('wifi.hiddenSsid')}</td>
                <td>{signalBars(network.rssi)} <span className="mono gd-mut">{network.rssi}</span></td>
                <td className="mono">{network.channel}</td>
                <td><span className="wc-chip">{network.authmode}</span></td>
                <td><button className="wc-btn ghost sm" type="button" disabled={saving} onClick={() => join(network)}>{t('wifi.join')}</button></td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>
    );
  };

  return (
    <>
      {factorySsid ? (
        <div className="wc-callout warn wifi-factory-warning" role="alert">
          <Icon name="alert" />
          <span><strong>{t('wifi.factoryTitle')}</strong> {t('wifi.factoryMessage')} <span className="mono">{recommendation}</span></span>
          <button className="wc-btn ghost sm" type="button" disabled={saving} onClick={fillRecommendation}>{t('wifi.useRecommended')}</button>
        </div>
      ) : null}
      <div className="gd-split even wifi-layout">
        <Card
          title={<span className="card-title-content"><Icon name="wifi" />{t('wifi.mode')}</span>}
          actions={<Switch checked={form.enabled} onChange={(checked) => update('enabled', checked)} label={t('wifi.enabled')} disabled={saving} />}
        >
          <p className="field-hint">{t('wifi.modeHint')}</p>
          <div className="wc-seg inline" role="group" aria-label={t('wifi.mode')}>
            <button type="button" className={`wc-seg-opt${mode === 'sta' ? ' active' : ''}`} aria-pressed={mode === 'sta'} disabled={saving} onClick={() => setMode('sta')}><Icon name="link" />{t('wifi.client')}</button>
            <button type="button" className={`wc-seg-opt${mode === 'ap' ? ' active' : ''}`} aria-pressed={mode === 'ap'} disabled={saving} onClick={() => setMode('ap')}><Icon name="radio" />{t('wifi.hotspot')}</button>
          </div>

          {mode === 'ap' ? (
            <div className="wc-form4 wifi-mode-form">
              <Field id="wifi-ap-ssid" label={t('wifi.hotspotSsid')} required className="span2" error={errors.ssid} hint={recommendation ? `${t('wifi.recommendation')} ${recommendation}` : undefined}>
                <input className="wc-input" maxLength={32} value={form.ssid} disabled={saving} onChange={(event) => update('ssid', event.currentTarget.value)} />
              </Field>
              <Field id="wifi-ap-password" label={t('wifi.hotspotPassword')} className="span2" error={errors.password} hint={snapshot.password_set ? t('wifi.passwordKeep') : t('wifi.passwordMinimum')}>
                <input className="wc-input" type="password" maxLength={63} value={form.password} placeholder={snapshot.password_set ? '••••••••' : ''} disabled={saving} onChange={(event) => update('password', event.currentTarget.value)} />
              </Field>
              <Field id="wifi-channel" label={t('wifi.channel')}>
                <select className="wc-select" value={form.channel} disabled={saving} onChange={(event) => update('channel', Number(event.currentTarget.value))}>
                  {Array.from({ length: 13 }, (_, index) => index + 1).map((channel) => <option key={channel} value={channel}>{channel}</option>)}
                </select>
              </Field>
              <Field id="wifi-max-connections" label={t('wifi.maxConnections')}>
                <input className="wc-input" type="number" min={1} max={10} value={form.maxConnections} disabled={saving} onChange={(event) => update('maxConnections', Number(event.currentTarget.value))} />
              </Field>
            </div>
          ) : (
            <div className="wifi-mode-form">
              <div className="wc-callout"><Icon name="info" /><span>{t('wifi.clientInfo')}</span></div>
              <div className="wc-form4">
                <Field id="wifi-sta-ssid" label={t('wifi.uplinkSsid')} required className="span2" error={errors.staSsid}>
                  <input className="wc-input" maxLength={32} value={form.staSsid} disabled={saving} onChange={(event) => update('staSsid', event.currentTarget.value)} />
                </Field>
                <Field id="wifi-sta-password" label={t('wifi.uplinkPassword')} className="span2" error={errors.staPassword} hint={snapshot.sta.password_set ? t('wifi.passwordKeep') : undefined}>
                  <input className="wc-input" type="password" maxLength={63} value={form.staPassword} placeholder={snapshot.sta.password_set ? '••••••••' : ''} disabled={saving} onChange={(event) => update('staPassword', event.currentTarget.value)} />
                </Field>
              </div>
              <p className="field-hint">{t('wifi.scanJoinHint')}</p>
            </div>
          )}

          <div className="wc-formbar">
            <button className="wc-btn ghost" type="button" disabled={saving} onClick={reset}>{t('common.actions.reset')}</button>
            <button className="wc-btn primary" type="button" disabled={saving} onClick={() => void save()}>{saving ? t('common.state.saving') : t('common.actions.save')}</button>
            <span className="field-hint">{t('wifi.saveHint')}</span>
          </div>
        </Card>

        <Card
          title={<span className="card-title-content"><Icon name="wifi" />{t('wifi.nearby')}</span>}
          actions={mode === 'sta' ? <button className="wc-btn ghost sm" type="button" disabled={saving || (scanStarted && scanState.status === 'loading')} onClick={beginScan}><Icon name="refresh" />{t('wifi.scan')}</button> : null}
        >
          <SharedGatewayStatus value={staStatus}>{(current) => <>
            <div className="gd-row wifi-uplink-status"><span className="k">{t('wifi.uplinkStatus')}</span><span className="v">{current.sta_connected ? <StatusPill kind="success">{t('wifi.connected')}</StatusPill> : <StatusPill>{t('wifi.disconnected')}</StatusPill>}</span></div>
            {current.sta_connected ? <p className="mono wifi-uplink-detail">{current.sta_ssid} · {current.sta_ip} · {current.sta_rssi} dBm</p> : null}
          </>}</SharedGatewayStatus>
          {scanContent()}
        </Card>
      </div>
    </>
  );
}

export function WifiPage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource((signal) => api.getWifi(signal), {
    timeoutMs: 10_000,
    isEmpty: (config) => !config,
  });

  return (
    <div className="network-config-page wifi-page">
      <h1 className="page-heading">{t('nav.wifi')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('wifi.intro')}</span></div>
      <ConfigResource state={resource}>
        {(config) => <WifiConfiguration key={`${config.enabled}-${config.ssid}-${config.sta.enabled}`} initialConfig={config} />}
      </ConfigResource>
    </div>
  );
}
