import { useRef, useState, type ChangeEvent, type FormEvent } from 'react';

import { useApi } from '../../api/context';
import type { WireGuardConfig, WireGuardState, WireGuardStatus, WireGuardUpdate } from '../../api/types';
import { AsyncState } from '../../components/AsyncState';
import { Card, Field, InfoGrid, InfoItem, StatusPill, Switch, type StatusKind } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import { usePolling } from '../../hooks/usePolling';
import { useI18n } from '../../i18n/I18nProvider';
import type { TranslationKey } from '../../i18n/catalog';
import { parseWireGuardConf } from './confParser';
import {
  isFullTunnelCidrs,
  parseAllowedIpsText,
  validateWireGuardForm,
  type WireGuardFieldErrors,
} from './validation';

type StatusState =
  | { status: 'loading' }
  | { status: 'success'; data: WireGuardStatus }
  | { status: 'error'; error: unknown };

function errorText(error: unknown): string {
  return error instanceof Error && error.message ? error.message : String(error);
}

function legacyCopyText(text: string): boolean {
  const activeElement = document.activeElement instanceof HTMLElement ? document.activeElement : null;
  const textarea = document.createElement('textarea');
  textarea.value = text;
  textarea.setAttribute('readonly', '');
  textarea.style.position = 'fixed';
  textarea.style.left = '-9999px';
  textarea.style.opacity = '0';
  document.body.appendChild(textarea);
  textarea.focus();
  textarea.select();
  try {
    return document.execCommand('copy');
  } catch {
    return false;
  } finally {
    textarea.remove();
    activeElement?.focus();
  }
}

async function copyText(text: string): Promise<boolean> {
  if (navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      return true;
    } catch {
      // Fallback for plain HTTP gateway console origins.
    }
  }
  return legacyCopyText(text);
}

function formatBytes(bytes: number): string {
  if (bytes >= 1_048_576) return `${(bytes / 1_048_576).toFixed(2)} MiB`;
  if (bytes >= 1_024) return `${(bytes / 1_024).toFixed(1)} KiB`;
  return `${bytes} B`;
}

export function wireguardStatePresentation(
  state: WireGuardState,
): { kind: StatusKind; key: TranslationKey } {
  switch (state) {
    case 'connected':
      return { kind: 'success', key: 'wireguard.stateConnected' };
    case 'connecting':
    case 'resolving':
      return { kind: 'warning', key: 'wireguard.stateConnecting' };
    case 'waiting_time':
      return { kind: 'warning', key: 'wireguard.stateWaitingTime' };
    case 'waiting_uplink':
      return { kind: 'warning', key: 'wireguard.stateWaitingUplink' };
    case 'error':
      return { kind: 'error', key: 'wireguard.stateError' };
    default:
      return { kind: 'neutral', key: 'wireguard.stateDisabled' };
  }
}

function uplinkLabel(uplink: string, t: ReturnType<typeof useI18n>['t']): string {
  if (uplink === 'eth') return t('network.ethernet');
  if (uplink === 'wifi') return t('network.wifiSta');
  if (uplink === 'cellular') return t('network.cellular');
  return '—';
}

function WireGuardStatusPanel() {
  const api = useApi();
  const { t } = useI18n();
  const [state, setState] = useState<StatusState>({ status: 'loading' });

  usePolling((signal) => api.wireguardStatus(signal), {
    intervalMs: 5_000,
    onData: (data) => setState({ status: 'success', data }),
    onError: (error) => setState({ status: 'error', error }),
  });

  if (state.status === 'loading') {
    return <Card title={t('wireguard.statusTitle')}><div role="status">{t('async.loading')}</div></Card>;
  }
  if (state.status === 'error') {
    return (
      <Card title={t('wireguard.statusTitle')}>
        <div className="async-state compact" role="alert">
          <strong>{t('wireguard.statusFailed')}</strong>
          <p>{errorText(state.error)}</p>
        </div>
      </Card>
    );
  }

  const st = state.data;
  if (!st.enabled) {
    return (
      <Card title={t('wireguard.statusTitle')}>
        <div className="gd-empty" role="status">
          <Icon name="vpn" />
          <p>{t('wireguard.statusDisabledHint')}</p>
        </div>
      </Card>
    );
  }

  const badge = wireguardStatePresentation(st.state);
  const handshakeText = st.last_handshake_age_s >= 0
    ? `${st.last_handshake_age_s} s`
    : t('wireguard.handshakeNever');

  return (
    <Card title={t('wireguard.statusTitle')} actions={<span className="field-hint">{t('wireguard.refreshHint')}</span>}>
      <div className="remote-status-summary">
        <StatusPill kind={badge.kind}>{t(badge.key)}</StatusPill>
      </div>
      {!st.time_synced ? (
        <div className="wc-callout warn"><Icon name="alert" /><span>{t('wireguard.timeNotSyncedWarning')}</span></div>
      ) : null}
      {st.last_error ? <p className="field-error">{st.last_error}</p> : null}
      <InfoGrid className="remote-info-grid">
        <InfoItem label={t('wireguard.tunnelIp')} value={<span className="mono">{st.interface_ip || '—'}</span>} />
        <InfoItem label={t('wireguard.routingMode')} value={t(st.routing_mode === 'full' ? 'wireguard.modeFull' : 'wireguard.modeSplit')} />
        <InfoItem label={t('wireguard.activeUplink')} value={uplinkLabel(st.uplink, t)} />
        <InfoItem label={t('wireguard.resolvedEndpoint')} value={<span className="mono">{st.endpoint_ip || '—'}</span>} />
        <InfoItem label={t('wireguard.lastHandshake')} value={handshakeText} />
        <InfoItem label={t('wireguard.uptime')} value={st.peer_up ? `${st.uptime_s} s` : '—'} />
        <InfoItem label={t('wireguard.txTraffic')} value={`${formatBytes(st.tx_bytes)} (${st.tx_packets})`} />
        <InfoItem label={t('wireguard.rxTraffic')} value={`${formatBytes(st.rx_bytes)} (${st.rx_packets})`} />
        <InfoItem label={t('wireguard.handshakes')} value={st.handshake_count} />
      </InfoGrid>
    </Card>
  );
}

function WireGuardEditor({ initial }: { initial: WireGuardConfig }) {
  const api = useApi();
  const { t } = useI18n();
  const { pushToast } = useToast();

  const [enabled, setEnabled] = useState(initial.enabled);
  const [privateKey, setPrivateKey] = useState('');
  const [privateKeySet, setPrivateKeySet] = useState(initial.private_key_set);
  const [publicKey, setPublicKey] = useState(initial.public_key);
  const [publicKeyDirty, setPublicKeyDirty] = useState(false);
  const [address, setAddress] = useState(initial.address);
  const [listenPort, setListenPort] = useState(String(initial.listen_port));
  const [mtu, setMtu] = useState(String(initial.mtu));

  const [peerPublicKey, setPeerPublicKey] = useState(initial.peer.public_key);
  const [presharedKey, setPresharedKey] = useState('');
  const [presharedKeySet, setPresharedKeySet] = useState(initial.peer.preshared_key_set);
  const [clearPsk, setClearPsk] = useState(false);
  const [endpoint, setEndpoint] = useState(initial.peer.endpoint);
  const [port, setPort] = useState(String(initial.peer.port));
  const [allowedIpsText, setAllowedIpsText] = useState(initial.peer.allowed_ips.join(', '));
  const [persistentKeepalive, setPersistentKeepalive] = useState(String(initial.peer.persistent_keepalive));

  const [errors, setErrors] = useState<WireGuardFieldErrors>({});
  const [saving, setSaving] = useState(false);
  const [generating, setGenerating] = useState(false);
  const [importOpen, setImportOpen] = useState(false);
  const [confText, setConfText] = useState('');
  const [importWarnings, setImportWarnings] = useState<string[]>([]);
  const lock = useRef(false);

  const parsedPreview = parseAllowedIpsText(allowedIpsText);
  const fullTunnelSelected = isFullTunnelCidrs(parsedPreview.cidrs);

  const clearError = (field: keyof WireGuardFieldErrors) => {
    if (!errors[field]) return;
    setErrors((prev) => {
      const next = { ...prev };
      delete next[field];
      return next;
    });
  };

  const handleGenerateKeypair = async () => {
    if (generating || saving) return;
    setGenerating(true);
    try {
      const pair = await api.wireguardKeygen();
      setPrivateKey(pair.private_key);
      setPublicKey(pair.public_key);
      setPublicKeyDirty(false);
      clearError('privateKey');
      pushToast({ kind: 'success', title: t('wireguard.keygenSuccess'), message: t('wireguard.keygenHint') });
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('wireguard.keygenFailed'), message: errorText(error) });
    } finally {
      setGenerating(false);
    }
  };

  const handleCopyPublicKey = async () => {
    if (!publicKey) return;
    const copied = await copyText(publicKey);
    pushToast({
      kind: copied ? 'success' : 'error',
      title: t(copied ? 'wireguard.copyPubKeySuccess' : 'wireguard.copyPubKeyFailed'),
    });
  };

  const applyConfContent = (text: string) => {
    const result = parseWireGuardConf(text);
    if (!result.ok || !result.data) {
      pushToast({
        kind: 'error',
        title: t('wireguard.importFailed'),
        message: t((result.error ?? 'wireguard.importInvalidFormat') as TranslationKey),
      });
      return;
    }
    const d = result.data;
    if (d.privateKey !== undefined) {
      setPrivateKey(d.privateKey);
      setPublicKeyDirty(true);
    }
    if (d.address !== undefined) setAddress(d.address);
    if (d.listenPort !== undefined) setListenPort(d.listenPort);
    if (d.mtu !== undefined) setMtu(d.mtu);
    if (d.peerPublicKey !== undefined) setPeerPublicKey(d.peerPublicKey);
    if (d.presharedKey !== undefined) {
      setPresharedKey(d.presharedKey);
      setClearPsk(false);
    }
    if (d.endpoint !== undefined) setEndpoint(d.endpoint);
    if (d.port !== undefined) setPort(d.port);
    if (d.allowedIps !== undefined) setAllowedIpsText(d.allowedIps.join(', '));
    if (d.persistentKeepalive !== undefined) setPersistentKeepalive(d.persistentKeepalive);
    setErrors({});
    setImportWarnings(d.warnings);
    setImportOpen(false);
    pushToast({ kind: 'success', title: t('wireguard.importSuccess'), message: t('wireguard.importReviewHint') });
  };

  const handleConfFile = async (event: ChangeEvent<HTMLInputElement>) => {
    const file = event.currentTarget.files?.[0];
    event.currentTarget.value = '';
    if (!file) return;
    const text = await file.text();
    setConfText(text);
    applyConfContent(text);
  };

  const submit = async (event: FormEvent) => {
    event.preventDefault();
    if (lock.current) return;

    const checked = validateWireGuardForm({
      enabled,
      privateKey,
      privateKeySet,
      address,
      listenPort,
      mtu,
      peerPublicKey,
      presharedKey,
      endpoint,
      port,
      allowedIpsText,
      persistentKeepalive,
    });
    setErrors(checked.errors);
    if (Object.keys(checked.errors).length > 0) return;

    lock.current = true;
    setSaving(true);
    try {
      const body: WireGuardUpdate = {
        enabled,
        address: address.trim(),
        listen_port: checked.listenPort,
        mtu: checked.mtu,
        ...(privateKey.trim() ? { private_key: privateKey.trim() } : {}),
        peer: {
          public_key: peerPublicKey.trim(),
          endpoint: endpoint.trim(),
          port: checked.port,
          allowed_ips: checked.allowedIps,
          persistent_keepalive: checked.persistentKeepalive,
          ...(presharedKey.trim()
            ? { preshared_key: presharedKey.trim() }
            : clearPsk
              ? { clear_preshared_key: true }
              : {}),
        },
      };

      const res = await api.putWireGuard(body);
      if (privateKey.trim()) setPrivateKeySet(true);
      if (presharedKey.trim()) {
        setPresharedKeySet(true);
        setClearPsk(false);
      } else if (clearPsk) {
        setPresharedKeySet(false);
        setClearPsk(false);
      }
      if (typeof res.public_key === 'string') {
        setPublicKey(res.public_key);
      }
      setPrivateKey('');
      setPresharedKey('');
      setPublicKeyDirty(false);
      setAllowedIpsText(checked.allowedIps.join(', '));
      pushToast({ kind: 'success', title: t('wireguard.saved'), message: t('wireguard.savedHint') });
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('wireguard.saveFailed'), message: errorText(error) });
    } finally {
      lock.current = false;
      setSaving(false);
    }
  };

  return (
    <form className="wireguard-editor" onSubmit={(event) => void submit(event)}>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('wireguard.intro')}</span></div>
      {importWarnings.length > 0 ? (
        <div className="wc-callout warn" role="status">
          <Icon name="alert" />
          <span>{importWarnings.map((key) => t(key as TranslationKey)).join(' ')}</span>
        </div>
      ) : null}
      <div className="gd-split remote-layout">
        <div className="remote-primary">
          <Card
            actions={
              <button
                type="button"
                className="wc-btn ghost sm"
                disabled={saving}
                onClick={() => setImportOpen((v) => !v)}
              >
                <Icon name="file" />
                {t('wireguard.importConf')}
              </button>
            }
          >
            <div className="remote-enable-row">
              <Switch checked={enabled} disabled={saving} onChange={setEnabled} label={t('wireguard.enabled')} />
              <span className="field-hint">{t('wireguard.enabledHint')}</span>
            </div>

            {importOpen ? (
              <div className="wireguard-import-box">
                <Field id="wg-conf-paste" label={t('wireguard.importPasteLabel')} hint={t('wireguard.importPasteHint')}>
                  <textarea
                    id="wg-conf-paste"
                    className="wc-input mono wireguard-conf-textarea"
                    rows={7}
                    value={confText}
                    placeholder={'[Interface]\nPrivateKey = ...\nAddress = 10.8.0.2/24\n\n[Peer]\nPublicKey = ...\nEndpoint = vpn.example.com:51820\nAllowedIPs = 10.8.0.0/24'}
                    onChange={(event) => setConfText(event.currentTarget.value)}
                  />
                </Field>
                <div className="wireguard-import-actions">
                  <label className="wc-btn ghost sm">
                    {t('wireguard.importPickFile')}
                    <input type="file" accept=".conf,.txt" hidden onChange={(event) => void handleConfFile(event)} />
                  </label>
                  <button type="button" className="wc-btn primary sm" onClick={() => applyConfContent(confText)}>
                    {t('wireguard.importApply')}
                  </button>
                  <button type="button" className="wc-btn ghost sm" onClick={() => setImportOpen(false)}>
                    {t('common.actions.cancel')}
                  </button>
                </div>
              </div>
            ) : null}

            <div className="wc-hline" />
            <h2 className="remote-section-title">{t('wireguard.interfaceSection')}</h2>
            <div className="wc-form4 remote-form-grid">
              <div className="span2 wireguard-field-group">
                <Field
                  id="wg-private-key"
                  label={t('wireguard.privateKey')}
                  required={enabled && !privateKeySet}
                  hint={privateKeySet && !privateKey ? t('wireguard.secretKeepHint') : undefined}
                  error={errors.privateKey ? t(errors.privateKey as TranslationKey) : undefined}
                >
                  <input
                    className="wc-input mono"
                    type="password"
                    autoComplete="new-password"
                    spellCheck={false}
                    value={privateKey}
                    disabled={saving || generating}
                    placeholder={privateKeySet ? t('wireguard.secretKeepHint') : t('wireguard.keyPlaceholder')}
                    onChange={(event) => {
                      setPrivateKey(event.currentTarget.value);
                      setPublicKeyDirty(true);
                      clearError('privateKey');
                    }}
                  />
                </Field>
                <div className="wireguard-presets">
                  <button
                    type="button"
                    className="wc-btn ghost sm"
                    disabled={saving || generating}
                    onClick={() => void handleGenerateKeypair()}
                  >
                    {generating ? t('wireguard.generating') : t('wireguard.generateKeypair')}
                  </button>
                </div>
              </div>

              <div className="span2 wireguard-field-group">
                <Field
                  id="wg-public-key"
                  label={t('wireguard.localPublicKey')}
                  hint={publicKeyDirty ? t('wireguard.publicKeyAfterSave') : t('wireguard.localPublicKeyHint')}
                >
                  <input
                    className="wc-input mono"
                    readOnly
                    value={publicKeyDirty ? '' : publicKey}
                    placeholder={publicKeyDirty ? t('wireguard.publicKeyAfterSave') : '—'}
                  />
                </Field>
                <div className="wireguard-presets">
                  <button
                    type="button"
                    className="wc-btn ghost sm"
                    disabled={!publicKey || publicKeyDirty}
                    onClick={() => void handleCopyPublicKey()}
                  >
                    <Icon name="copy" />
                    {t('wireguard.copyPublicKey')}
                  </button>
                </div>
              </div>

              <Field
                id="wg-address"
                className="span2"
                label={t('wireguard.address')}
                required={enabled}
                hint={t('wireguard.addressHint')}
                error={errors.address ? t(errors.address as TranslationKey) : undefined}
              >
                <input
                  id="wg-address"
                  className="wc-input mono"
                  spellCheck={false}
                  value={address}
                  disabled={saving}
                  placeholder="10.8.0.2/24"
                  onChange={(event) => { setAddress(event.currentTarget.value); clearError('address'); }}
                />
              </Field>

              <Field
                id="wg-mtu"
                label="MTU"
                error={errors.mtu ? t(errors.mtu as TranslationKey) : undefined}
              >
                <input
                  id="wg-mtu"
                  className="wc-input"
                  inputMode="numeric"
                  value={mtu}
                  disabled={saving}
                  onChange={(event) => { setMtu(event.currentTarget.value); clearError('mtu'); }}
                />
              </Field>

              <Field
                id="wg-listen-port"
                label={t('wireguard.listenPort')}
                hint={t('wireguard.listenPortHint')}
                error={errors.listenPort ? t(errors.listenPort as TranslationKey) : undefined}
              >
                <input
                  id="wg-listen-port"
                  className="wc-input"
                  inputMode="numeric"
                  value={listenPort}
                  disabled={saving}
                  onChange={(event) => { setListenPort(event.currentTarget.value); clearError('listenPort'); }}
                />
              </Field>
            </div>

            <div className="wc-hline" />
            <h2 className="remote-section-title">{t('wireguard.peerSection')}</h2>
            <div className="wc-form4 remote-form-grid">
              <Field
                id="wg-peer-public-key"
                className="span2"
                label={t('wireguard.peerPublicKey')}
                required={enabled}
                error={errors.peerPublicKey ? t(errors.peerPublicKey as TranslationKey) : undefined}
              >
                <input
                  id="wg-peer-public-key"
                  className="wc-input mono"
                  spellCheck={false}
                  value={peerPublicKey}
                  disabled={saving}
                  placeholder={t('wireguard.keyPlaceholder')}
                  onChange={(event) => { setPeerPublicKey(event.currentTarget.value); clearError('peerPublicKey'); }}
                />
              </Field>

              <Field
                id="wg-endpoint"
                className="span2"
                label={t('wireguard.endpoint')}
                required={enabled}
                error={errors.endpoint ? t(errors.endpoint as TranslationKey) : undefined}
              >
                <input
                  id="wg-endpoint"
                  className="wc-input mono"
                  spellCheck={false}
                  value={endpoint}
                  disabled={saving}
                  placeholder="vpn.example.com"
                  onChange={(event) => { setEndpoint(event.currentTarget.value); clearError('endpoint'); }}
                />
              </Field>

              <Field
                id="wg-port"
                label={t('wireguard.endpointPort')}
                required={enabled}
                error={errors.port ? t(errors.port as TranslationKey) : undefined}
              >
                <input
                  id="wg-port"
                  className="wc-input"
                  inputMode="numeric"
                  value={port}
                  disabled={saving}
                  onChange={(event) => { setPort(event.currentTarget.value); clearError('port'); }}
                />
              </Field>

              <Field
                id="wg-keepalive"
                label={t('wireguard.keepalive')}
                hint={t('wireguard.keepaliveHint')}
                error={errors.persistentKeepalive ? t(errors.persistentKeepalive as TranslationKey) : undefined}
              >
                <input
                  id="wg-keepalive"
                  className="wc-input"
                  inputMode="numeric"
                  value={persistentKeepalive}
                  disabled={saving}
                  onChange={(event) => { setPersistentKeepalive(event.currentTarget.value); clearError('persistentKeepalive'); }}
                />
              </Field>

              <div className="span2 wireguard-field-group">
                <Field
                  id="wg-allowed-ips"
                  label={t('wireguard.allowedIps')}
                  required={enabled}
                  hint={t('wireguard.allowedIpsHint')}
                  error={errors.allowedIps ? t(errors.allowedIps as TranslationKey) : undefined}
                >
                  <input
                    className="wc-input mono"
                    spellCheck={false}
                    value={allowedIpsText}
                    disabled={saving}
                    placeholder="10.8.0.0/24, 172.16.0.0/16"
                    onChange={(event) => { setAllowedIpsText(event.currentTarget.value); clearError('allowedIps'); }}
                  />
                </Field>
                <div className="wireguard-presets">
                  <button
                    type="button"
                    className="wc-btn ghost sm"
                    disabled={saving}
                    onClick={() => { setAllowedIpsText('10.8.0.0/24'); clearError('allowedIps'); }}
                  >
                    {t('wireguard.presetSplit')}
                  </button>
                  <button
                    type="button"
                    className="wc-btn ghost sm"
                    disabled={saving}
                    onClick={() => { setAllowedIpsText('0.0.0.0/0'); clearError('allowedIps'); }}
                  >
                    {t('wireguard.presetFull')}
                  </button>
                </div>
              </div>

              <div className="span2 wireguard-field-group">
                <Field
                  id="wg-psk"
                  label={t('wireguard.presharedKey')}
                  hint={presharedKeySet && !clearPsk && !presharedKey ? t('wireguard.secretKeepHint') : t('wireguard.presharedKeyOptional')}
                  error={errors.presharedKey ? t(errors.presharedKey as TranslationKey) : undefined}
                >
                  <input
                    className="wc-input mono"
                    type="password"
                    autoComplete="new-password"
                    spellCheck={false}
                    value={presharedKey}
                    disabled={saving || clearPsk}
                    placeholder={presharedKeySet && !clearPsk ? t('wireguard.secretKeepHint') : t('wireguard.presharedKeyOptional')}
                    onChange={(event) => { setPresharedKey(event.currentTarget.value); clearError('presharedKey'); }}
                  />
                </Field>
                {presharedKeySet ? (
                  <div className="wireguard-clear-psk">
                    <Switch
                      checked={clearPsk}
                      disabled={saving}
                      onChange={(checked) => {
                        setClearPsk(checked);
                        if (checked) setPresharedKey('');
                      }}
                      label={t('wireguard.clearPsk')}
                    />
                  </div>
                ) : null}
              </div>
            </div>

            {fullTunnelSelected ? (
              <div className="wc-callout info">
                <Icon name="info" />
                <span>{t('wireguard.fullTunnelNotice')}</span>
              </div>
            ) : null}

            <div className="wc-formbar remote-actions">
              <button className="wc-btn primary" type="submit" disabled={saving}>
                {saving ? t('common.state.saving') : t('wireguard.saveApply')}
              </button>
              <span className="field-hint">{t('wireguard.applyHint')}</span>
            </div>
          </Card>
        </div>
        <aside className="gd-side">
          <WireGuardStatusPanel />
        </aside>
      </div>
    </form>
  );
}

export function WireGuardPage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource((signal) => api.getWireGuard(signal), {
    timeoutMs: 10_000,
    isEmpty: (config) => !config || !config.peer,
  });

  return (
    <div className="network-config-page wireguard-page">
      <h1 className="page-heading">{t('wireguard.pageTitle')}</h1>
      <AsyncState state={resource}>
        {(config) => <WireGuardEditor key={`${config.address}|${config.peer.public_key}|${config.enabled}`} initial={config} />}
      </AsyncState>
    </div>
  );
}
