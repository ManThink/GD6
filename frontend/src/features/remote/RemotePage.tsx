import { useRef, useState, type FormEvent } from 'react';

import { useApi } from '../../api/context';
import type { CertKind, RemoteConfig, RemoteStatus, RemoteUpdate } from '../../api/types';
import { AsyncState } from '../../components/AsyncState';
import { useConfirm } from '../../components/Dialog';
import { Card, Field, InfoGrid, InfoItem, StatusPill, Switch } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import { usePolling } from '../../hooks/usePolling';
import { useI18n } from '../../i18n/I18nProvider';
import { CertificateField } from '../lns/CertificateField';

type StatusState =
  | { status: 'loading' }
  | { status: 'success'; data: RemoteStatus }
  | { status: 'empty' }
  | { status: 'error'; error: unknown };

function errorText(error: unknown): string {
  return error instanceof Error && error.message ? error.message : String(error);
}

function parseKeepalive(value: string): number | null {
  if (!/^\d+$/.test(value)) return null;
  const parsed = Number(value);
  return Number.isInteger(parsed) && parsed >= 5 && parsed <= 3_600 ? parsed : null;
}

function RemoteStatusPanel() {
  const api = useApi();
  const { t } = useI18n();
  const [state, setState] = useState<StatusState>({ status: 'loading' });
  usePolling((signal) => api.remoteStatus(signal), {
    intervalMs: 5_000,
    onData: (data) => setState(data.enabled ? { status: 'success', data } : { status: 'empty' }),
    onError: (error) => setState({ status: 'error', error }),
  });

  if (state.status === 'loading') return <Card title={t('remote.statusTitle')}><div role="status">{t('async.loading')}</div></Card>;
  if (state.status === 'empty') return <Card title={t('remote.statusTitle')}><div className="gd-empty" role="status"><Icon name="cloud" /><p>{t('remote.statusEmpty')}</p></div></Card>;
  if (state.status === 'error') return <Card title={t('remote.statusTitle')}><div className="async-state compact" role="alert"><strong>{t('remote.statusFailed')}</strong><p>{errorText(state.error)}</p></div></Card>;
  const status = state.data;
  return (
    <Card title={t('remote.statusTitle')} actions={<span className="field-hint">{t('remote.refreshHint')}</span>}>
      <div className="remote-status-summary"><StatusPill kind={status.broker_connected ? 'success' : 'error'}>{t(status.broker_connected ? 'remote.connected' : 'remote.disconnected')}</StatusPill></div>
      {!status.broker_connected && status.last_disconnect_reason ? <p className="field-error">{status.last_disconnect_reason}</p> : null}
      <InfoGrid className="remote-info-grid">
        <InfoItem label="Broker" value={status.broker_uri || '—'} />
        <InfoItem label={t('remote.uptime')} value={status.broker_connected ? `${status.uptime_s} s` : '—'} />
        <InfoItem label={t('remote.requests')} value={status.rx_request_count} />
        <InfoItem label={t('remote.responses')} value={status.tx_response_count} />
        <InfoItem label={t('remote.authFailures')} value={status.auth_fail_count} />
        <InfoItem label={t('remote.lastOperation')} value={status.last_op || '—'} />
      </InfoGrid>
      {status.auth_fail_count > 0 ? <div className="wc-callout warn remote-auth-warning"><Icon name="alert" /><span>{t('remote.authFailureWarning')}</span></div> : null}
    </Card>
  );
}

function RemoteConfiguration({ initial }: { initial: RemoteConfig }) {
  const api = useApi();
  const confirm = useConfirm();
  const { t } = useI18n();
  const { pushToast } = useToast();
  const [config, setConfig] = useState(initial);
  const [password, setPassword] = useState('');
  const [keepalive, setKeepalive] = useState(String(initial.keepalive));
  const [keepaliveError, setKeepaliveError] = useState(false);
  const [saving, setSaving] = useState(false);
  const lock = useRef(false);

  const set = <K extends keyof RemoteConfig>(key: K, value: RemoteConfig[K]) => setConfig((current) => ({ ...current, [key]: value }));
  const setTls = (key: 'use_bundle' | 'client_auth', value: boolean) => setConfig((current) => ({ ...current, tls: { ...current.tls, [key]: value } }));
  const certificateChanged = (kind: CertKind, present: boolean) => {
    const key = `${kind}_present` as 'ca_present' | 'cert_present' | 'key_present';
    setConfig((current) => ({ ...current, tls: { ...current.tls, [key]: present } }));
  };

  const submit = async (event: FormEvent) => {
    event.preventDefault();
    if (lock.current) return;
    lock.current = true;
    setSaving(true);
    const snapshot = { config: { ...config, tls: { ...config.tls } }, password, keepalive };
    const parsedKeepalive = parseKeepalive(snapshot.keepalive);
    try {
      if (snapshot.config.enabled && !snapshot.config.broker_uri.trim()) {
        pushToast({ kind: 'error', title: t('remote.brokerRequired') });
        return;
      }
      if (parsedKeepalive === null) {
        setKeepaliveError(true);
        return;
      }
      if (snapshot.config.enabled) {
        let auth;
        try {
          auth = await api.authState();
        } catch (error: unknown) {
          pushToast({ kind: 'error', title: t('remote.authStateFailed'), message: errorText(error) });
          return;
        }
        if (auth.using_default) {
          const accepted = await confirm({ title: t('remote.defaultConfirmTitle'), message: t('remote.defaultConfirmMessage'), confirmLabel: t('remote.defaultConfirmAction'), kind: 'danger' });
          if (!accepted) return;
        }
      }
      const body: RemoteUpdate = {
        enabled: snapshot.config.enabled,
        broker_uri: snapshot.config.broker_uri,
        client_id: snapshot.config.client_id,
        username: snapshot.config.username,
        qos: snapshot.config.qos,
        keepalive: parsedKeepalive,
        clean_session: snapshot.config.clean_session,
        topic_req: snapshot.config.topic_req,
        topic_resp: snapshot.config.topic_resp,
        tls: { use_bundle: snapshot.config.tls.use_bundle, client_auth: snapshot.config.tls.client_auth },
        ...(snapshot.password ? { password: snapshot.password } : {}),
      };
      await api.putRemote(body);
      setPassword('');
      if (snapshot.password) setConfig((current) => ({ ...current, password_set: true }));
      pushToast({ kind: 'success', title: t('remote.saved'), message: t('remote.savedHint') });
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('remote.saveFailed'), message: errorText(error) });
    } finally {
      lock.current = false;
      setSaving(false);
    }
  };

  return (
    <form className="remote-editor" onSubmit={(event) => void submit(event)}>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('remote.intro')}</span></div>
      <div className="wc-callout warn"><Icon name="alert" /><span>{t('remote.securityWarning')}</span></div>
      <div className="gd-split remote-layout">
        <div className="remote-primary">
          <Card>
            <div className="remote-enable-row"><Switch checked={config.enabled} disabled={saving} onChange={(value) => set('enabled', value)} label={t('remote.enabled')} /><span className="field-hint">{t('remote.enabledHint')}</span></div>
            <div className="wc-hline" />
            <h2 className="remote-section-title">{t('remote.brokerTitle')}</h2>
            <div className="wc-form4 remote-form-grid">
              <Field id="remote-broker" className="span2" label={t('remote.broker')} required><input className="wc-input" value={config.broker_uri} disabled={saving} onChange={(event) => set('broker_uri', event.currentTarget.value)} /></Field>
              <Field id="remote-client" label={t('remote.clientId')}><input className="wc-input" value={config.client_id} disabled={saving} onChange={(event) => set('client_id', event.currentTarget.value)} /></Field>
              <Field id="remote-username" label={t('remote.username')}><input className="wc-input" value={config.username} disabled={saving} onChange={(event) => set('username', event.currentTarget.value)} /></Field>
              <Field id="remote-password" label={t('remote.password')} hint={config.password_set ? t('remote.passwordKeep') : undefined}><input className="wc-input" type="password" autoComplete="new-password" value={password} disabled={saving} placeholder={config.password_set ? t('remote.passwordKeep') : undefined} onChange={(event) => setPassword(event.currentTarget.value)} /></Field>
              <Field id="remote-qos" label="QoS"><select className="wc-input" value={config.qos} disabled={saving} onChange={(event) => set('qos', Number(event.currentTarget.value) as 0 | 1)}><option value={0}>QoS 0</option><option value={1}>QoS 1</option></select></Field>
              <Field id="remote-keepalive" label="Keepalive (s)" error={keepaliveError ? t('remote.keepaliveInvalid') : undefined}><input className="wc-input" inputMode="numeric" min={5} max={3600} value={keepalive} disabled={saving} onChange={(event) => { setKeepalive(event.currentTarget.value); setKeepaliveError(false); }} /></Field>
            </div>
            <h2 className="remote-section-title">{t('remote.topicTitle')}</h2>
            <div className="wc-form4 remote-form-grid">
              <Field id="remote-topic-request" className="span2" label={t('remote.topicRequest')}><input className="wc-input" value={config.topic_req} disabled={saving} onChange={(event) => set('topic_req', event.currentTarget.value)} /></Field>
              <Field id="remote-topic-response" className="span2" label={t('remote.topicResponse')}><input className="wc-input" value={config.topic_resp} disabled={saving} onChange={(event) => set('topic_resp', event.currentTarget.value)} /></Field>
            </div>
            <div className="wc-hline" />
            <h2 className="remote-section-title">{t('remote.sessionTls')}</h2>
            <div className="remote-switches">
              <Switch checked={config.clean_session} disabled={saving} onChange={(value) => set('clean_session', value)} label={t('remote.cleanSession')} />
              <Switch checked={config.tls.use_bundle} disabled={saving} onChange={(value) => setTls('use_bundle', value)} label={t('remote.useBundle')} />
              <Switch checked={config.tls.client_auth} disabled={saving} onChange={(value) => setTls('client_auth', value)} label={t('remote.clientAuth')} />
            </div>
            <div className="wc-form4 remote-certificates">
              {!config.tls.use_bundle ? <CertificateField scope="remote" kind="ca" label={t('remote.caCertificate')} present={config.tls.ca_present} busy={saving} onChanged={certificateChanged} /> : null}
              {config.tls.client_auth ? <CertificateField scope="remote" kind="cert" label={t('remote.clientCertificate')} present={config.tls.cert_present} busy={saving} onChanged={certificateChanged} /> : null}
              {config.tls.client_auth ? <CertificateField scope="remote" kind="key" label={t('remote.clientKey')} present={config.tls.key_present} busy={saving} onChanged={certificateChanged} /> : null}
            </div>
            <div className="wc-formbar remote-actions"><button className="wc-btn primary" type="submit" disabled={saving}>{saving ? t('common.state.saving') : t('remote.saveApply')}</button><span className="field-hint">{t('remote.applyHint')}</span></div>
          </Card>
        </div>
        <aside className="gd-side"><RemoteStatusPanel /></aside>
      </div>
    </form>
  );
}

export function RemotePage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource((signal) => api.getRemote(signal), { timeoutMs: 10_000, isEmpty: (data) => !data });
  return <div className="remote-page"><h1 className="page-heading">{t('remote.pageTitle')}</h1><AsyncState state={resource}>{(config) => <RemoteConfiguration initial={config} />}</AsyncState></div>;
}
