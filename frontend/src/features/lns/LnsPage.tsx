import { useCallback, useRef, useState, type DragEvent, type FormEvent, type ReactNode } from 'react';

import { useApi } from '../../api/context';
import type {
  BridgeConfig,
  BridgeStatus,
  BridgeUpdate,
  CertKind,
  LoraConfig,
  LoraUpdate,
  StationConfig,
  StationEndpointUpdate,
  StationUpdate,
} from '../../api/types';
import { AsyncState } from '../../components/AsyncState';
import { useConfirm } from '../../components/Dialog';
import { Card, Field, InfoGrid, InfoItem, StatusPill, Switch } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import { usePolling } from '../../hooks/usePolling';
import { useI18n } from '../../i18n/I18nProvider';
import { CertificateField } from './CertificateField';
import {
  PROTO,
  VENDORS,
  driverForProtocol,
  inferSelection,
  protocolsForVendor,
  selectVendor,
  type Protocol,
  type Vendor,
} from './model';
import {
  parseMqttKeepalive,
  validateStationCredential,
  validateStationUri,
  type StationCredentialKind,
  type StationValidationError,
} from './validation';

const VENDOR_STORAGE_KEY = 'gd6.vendor';
type StationField = 'uri' | StationCredentialKind;
type StationFieldErrors = Partial<Record<StationField, string>>;

type TargetPlan =
  | { kind: 'udp'; body: LoraUpdate }
  | { kind: 'mqtt'; body: BridgeUpdate; passwordChanged: boolean }
  | { kind: 'station'; category: 'tc' | 'cups'; body: StationUpdate; endpoint: StationEndpointUpdate };

interface LnsData {
  lora: LoraConfig;
  bridge: BridgeConfig;
  station: StationConfig;
}

type PollState =
  | { status: 'loading' }
  | { status: 'success'; data: BridgeStatus }
  | { status: 'empty' }
  | { status: 'error'; error: unknown }
  | { status: 'timeout' };

const PROTOCOL_LABELS: Record<Protocol, string> = {
  tkl_mqtt: 'ThinkLink MQTT',
  udp: 'Semtech UDP',
  bs_cups: 'BasicStation CUPS',
  bs_lns: 'BasicStation LNS',
};

const PROTOCOL_HINT_KEYS = {
  tkl_mqtt: 'lns.protocolHintMqtt',
  udp: 'lns.protocolHintUdp',
  bs_cups: 'lns.protocolHintCups',
  bs_lns: 'lns.protocolHintLns',
} as const;

const VENDOR_HINT_KEYS = {
  thinklink: 'lns.vendorHintThinklink',
  chirpstack: 'lns.vendorHintChirpstack',
  ttn: 'lns.vendorHintTtn',
} as const;

function errorText(error: unknown): string {
  return error instanceof Error && error.message ? error.message : String(error);
}

function integer(value: string, fallback = 0): number {
  const parsed = Number.parseInt(value, 10);
  return Number.isFinite(parsed) ? parsed : fallback;
}

function trimmed(value: string): string | undefined {
  const result = value.trim();
  return result || undefined;
}

async function pollStatus(apiCall: (signal: AbortSignal) => Promise<BridgeStatus>, signal: AbortSignal): Promise<BridgeStatus> {
  const controller = new AbortController();
  const timeoutError = new DOMException('Timeout', 'TimeoutError');
  let timedOut = false;
  let timeout = 0;
  let rejectDeadline: ((error: DOMException) => void) | undefined;
  const deadline = new Promise<never>((_, reject) => {
    rejectDeadline = reject;
    timeout = window.setTimeout(() => {
      timedOut = true;
      reject(timeoutError);
      controller.abort();
    }, 4_000);
  });
  const abort = () => {
    controller.abort();
    rejectDeadline?.(new DOMException('Aborted', 'AbortError'));
  };
  signal.addEventListener('abort', abort, { once: true });
  try {
    const request = apiCall(controller.signal).catch((error: unknown) => {
      if (timedOut && error instanceof DOMException && error.name === 'AbortError') throw timeoutError;
      throw error;
    });
    return await Promise.race([request, deadline]);
  } finally {
    window.clearTimeout(timeout);
  }
}

function BridgeStatusPanel() {
  const api = useApi();
  const { t } = useI18n();
  const [state, setState] = useState<PollState>({ status: 'loading' });
  const poll = useCallback((signal: AbortSignal) => pollStatus((innerSignal) => api.bridgeStatus(innerSignal), signal), [api]);
  const controls = usePolling(poll, {
    intervalMs: 5_000,
    onData: (data) => setState(data.enabled ? { status: 'success', data } : { status: 'empty' }),
    onError: (error) => setState(error instanceof DOMException && error.name === 'TimeoutError'
      ? { status: 'timeout' }
      : { status: 'error', error }),
  });

  const retry = () => {
    setState({ status: 'loading' });
    controls.refresh();
  };

  let content: ReactNode;
  if (state.status === 'loading') {
    content = <div className="async-state compact" role="status" aria-live="polite">{t('async.loading')}</div>;
  } else if (state.status === 'empty') {
    content = <div className="async-state compact gd-empty" role="status"><p>{t('lns.bridgeDisabled')}</p><button type="button" onClick={retry}>{t('common.actions.retry')}</button></div>;
  } else if (state.status === 'timeout' || state.status === 'error') {
    content = (
      <div className="async-state compact" role="alert">
        <h3>{t(state.status === 'timeout' ? 'async.timeout.title' : 'lns.bridgeStatusFailed')}</h3>
        {state.status === 'error' ? <p>{errorText(state.error)}</p> : <p>{t('async.timeout.message')}</p>}
        <button type="button" onClick={retry}>{t('common.actions.retry')}</button>
      </div>
    );
  } else {
    const status = state.data;
    content = (
      <>
        <div className="lns-bridge-summary">
          <StatusPill kind={status.broker_connected ? 'success' : 'error'}>
            {t(status.broker_connected ? 'lns.bridgeConnected' : 'lns.bridgeDisconnected')}
          </StatusPill>
        </div>
        {status.last_disconnect_reason ? <p className="field-error">{status.last_disconnect_reason}</p> : null}
        <InfoGrid>
          <InfoItem label={t('lns.broker')} value={status.broker_uri || '—'} />
          <InfoItem label={t('lns.uptime')} value={status.broker_connected ? `${status.uptime_s} s` : '—'} />
          <InfoItem label={t('lns.uplinkCount')} value={`${status.rx_uplink_count} / ${status.tx_publish_count}`} />
          <InfoItem label={t('lns.publishErrors')} value={status.publish_error_count} />
          <InfoItem label={t('lns.downlinkCount')} value={`${status.rx_subscribe_count} / ${status.tx_pullresp_count}`} />
        </InfoGrid>
      </>
    );
  }

  return <Card title={<span className="card-title-content"><Icon name="cloud" />{t('lns.bridgeStatus')}</span>} actions={<span className="field-hint">{t('lns.fiveSecondRefresh')}</span>}>{content}</Card>;
}

function EffectivePanel({ lora, bridge, station }: LnsData) {
  const { t } = useI18n();
  const stationMode = station.cups.uri.trim() ? t('lns.effectiveCups') : t('lns.effectiveLns');
  const output = lora.uplink_driver === 'station' ? stationMode : bridge.enabled ? t('lns.effectiveMqtt') : t('lns.effectiveUdp');
  return (
    <Card title={<span className="card-title-content"><Icon name="pulse" />{t('lns.effectiveTitle')}</span>}>
      <InfoGrid>
        <InfoItem label={t('lns.uplinkDriver')} value={lora.uplink_driver === 'station' ? 'BasicStation' : 'Packet Forwarder'} />
        <InfoItem label={t('lns.outputMode')} value={output} />
        <InfoItem label={t('lns.gatewayEui')} value={lora.gateway_id} />
        <InfoItem label={t('lns.region')} value={lora.region} />
        <InfoItem label={t('lns.server')} value={lora.uplink_driver === 'station' ? station.tc.uri || '—' : lora.server_address || '—'} />
      </InfoGrid>
    </Card>
  );
}

function LnsConfiguration({ initial }: { initial: LnsData }) {
  const api = useApi();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const { t } = useI18n();
  const remembered = typeof window === 'undefined' ? null : window.localStorage.getItem(VENDOR_STORAGE_KEY);
  const inferred = inferSelection({ ...initial, rememberedVendor: remembered });
  const [vendor, setVendor] = useState<Vendor>(inferred.vendor);
  const [protocol, setProtocol] = useState<Protocol>(inferred.protocol);
  const [lora, setLora] = useState(initial.lora);
  const [bridge, setBridge] = useState(initial.bridge);
  const [station, setStation] = useState(initial.station);
  const [saving, setSaving] = useState(false);
  const saveLock = useRef(false);
  const [udp, setUdp] = useState({
    server: initial.lora.server_address,
    up: String(initial.lora.serv_port_up), down: String(initial.lora.serv_port_down),
    keepalive: String(initial.lora.keepalive_interval), stat: String(initial.lora.stat_interval),
    timeout: String(initial.lora.push_timeout_ms),
  });
  const [mqtt, setMqtt] = useState({
    broker: initial.bridge.broker_uri, clientId: initial.bridge.client_id, username: initial.bridge.username,
    password: '', keepalive: String(initial.bridge.keepalive), qosUp: initial.bridge.qos_up,
    qosDown: initial.bridge.qos_dn, portUp: String(initial.bridge.local_port_up), portDown: String(initial.bridge.local_port_dn),
    cleanSession: initial.bridge.clean_session, useBundle: initial.bridge.tls.use_bundle, clientAuth: initial.bridge.tls.client_auth,
  });
  const [stationDraft, setStationDraft] = useState({
    tc: { uri: initial.station.tc.uri, auth: initial.station.tc.auth === 'cert' ? 'cert' : 'token', trust: '', crt: '', key: '' },
    cups: { uri: initial.station.cups.uri, auth: initial.station.cups.auth === 'cert' ? 'cert' : 'token', trust: '', crt: '', key: '' },
  });
  const [mqttKeepaliveError, setMqttKeepaliveError] = useState<string | null>(null);
  const [stationErrors, setStationErrors] = useState<StationFieldErrors>({});
  const targetDriver = driverForProtocol(protocol);
  const busy = saving;

  const changeVendor = (next: Vendor) => {
    const selection = selectVendor(protocol, next);
    setVendor(selection.vendor);
    setProtocol(selection.protocol);
    window.localStorage.setItem(VENDOR_STORAGE_KEY, next);
  };

  const updateCertificate = (kind: CertKind, present: boolean) => {
    const key = `${kind}_present` as 'ca_present' | 'cert_present' | 'key_present';
    setBridge((current) => ({ ...current, tls: { ...current.tls, [key]: present } }));
  };

  const stationErrorMessage = (error: StationValidationError, category: 'tc' | 'cups'): string => {
    if (error === 'required') return t('validation.required');
    if (error === 'scheme') return t(category === 'tc' ? 'lns.wssRequired' : 'lns.httpsRequired');
    if (error === 'tooLarge') return t('lns.stationFieldTooLarge');
    if (error === 'certificatePem') return t('lns.certificatePemInvalid');
    return t('lns.privateKeyPemInvalid');
  };

  const dropCredential = async (event: DragEvent<HTMLTextAreaElement>, category: 'tc' | 'cups', key: StationCredentialKind) => {
    event.preventDefault();
    const file = event.dataTransfer.files[0];
    if (!file) return;
    const text = await file.text();
    const error = validateStationCredential(key, text, stationDraft[category].auth === 'cert');
    if (error) {
      setStationErrors((current) => ({ ...current, [key]: stationErrorMessage(error, category) }));
      return;
    }
    setStationErrors((current) => ({ ...current, [key]: undefined }));
    setStationDraft((current) => ({ ...current, [category]: { ...current[category], [key]: text } }));
  };

  const buildTargetPlan = (): TargetPlan | null => {
    setMqttKeepaliveError(null);
    setStationErrors({});
    if (protocol === 'udp') {
      if (!udp.server.trim()) {
        pushToast({ kind: 'error', title: t('lns.saveFailed'), message: t('validation.required') });
        return null;
      }
      const upPort = integer(udp.up);
      const downPort = integer(udp.down);
      if (upPort < 1 || upPort > 65_535 || downPort < 1 || downPort > 65_535) {
        pushToast({ kind: 'error', title: t('lns.saveFailed'), message: t('validation.invalidPort') });
        return null;
      }
      return {
        kind: 'udp',
        body: {
          server_address: udp.server.trim(), serv_port_up: upPort, serv_port_down: downPort,
          keepalive_interval: integer(udp.keepalive), stat_interval: integer(udp.stat), push_timeout_ms: integer(udp.timeout),
        },
      };
    }

    if (protocol === 'tkl_mqtt') {
      if (!mqtt.broker.trim()) {
        pushToast({ kind: 'error', title: t('lns.saveFailed'), message: t('validation.required') });
        return null;
      }
      const keepalive = parseMqttKeepalive(mqtt.keepalive);
      if (keepalive.error || keepalive.value === null) {
        setMqttKeepaliveError(t(keepalive.error === 'integer' ? 'lns.keepaliveInteger' : 'lns.keepaliveRange'));
        return null;
      }
      const localPortUp = integer(mqtt.portUp, 1700);
      const localPortDown = integer(mqtt.portDown, 1701);
      if (localPortUp < 1 || localPortUp > 65_535 || localPortDown < 1 || localPortDown > 65_535) {
        pushToast({ kind: 'error', title: t('lns.saveFailed'), message: t('validation.invalidPort') });
        return null;
      }
      const body: BridgeUpdate = {
        enabled: true, broker_uri: mqtt.broker.trim(), client_id: mqtt.clientId.trim(), username: mqtt.username.trim(),
        qos_up: mqtt.qosUp, qos_dn: mqtt.qosDown, keepalive: keepalive.value,
        clean_session: mqtt.cleanSession, local_port_up: localPortUp, local_port_dn: localPortDown,
        tls: { use_bundle: mqtt.useBundle, client_auth: mqtt.clientAuth },
      };
      const password = trimmed(mqtt.password);
      if (password) body.password = password;
      return { kind: 'mqtt', body, passwordChanged: Boolean(password) };
    }

    const category = PROTO[protocol].category;
    if (!category) return null;
    const draft = stationDraft[category];
    const certificateAuth = draft.auth === 'cert';
    const validation = {
      uri: validateStationUri(category, draft.uri),
      trust: validateStationCredential('trust', draft.trust, certificateAuth),
      crt: certificateAuth ? validateStationCredential('crt', draft.crt, true) : null,
      key: validateStationCredential('key', draft.key, certificateAuth),
    };
    const errors: StationFieldErrors = {};
    for (const [field, error] of Object.entries(validation) as Array<[StationField, StationValidationError | null]>) {
      if (error) errors[field] = stationErrorMessage(error, category);
    }
    if (Object.keys(errors).length > 0) {
      setStationErrors(errors);
      return null;
    }
    const endpoint: StationEndpointUpdate = { uri: draft.uri.trim() };
    const trust = trimmed(draft.trust);
    const key = trimmed(draft.key);
    const crt = certificateAuth ? trimmed(draft.crt) : undefined;
    if (trust) endpoint.trust = trust;
    if (crt) endpoint.crt = crt;
    if (key) endpoint.key = key;
    return { kind: 'station', category, body: { [category]: endpoint }, endpoint };
  };

  const save = async () => {
    if (saveLock.current) return;
    saveLock.current = true;
    setSaving(true);
    let completedWrites = 0;
    try {
      const plan = buildTargetPlan();
      if (!plan) return;
      const driverChanged = lora.uplink_driver !== targetDriver;
      const clearCups = protocol === 'bs_lns' && Boolean(station.cups.uri.trim());
      if (driverChanged) {
        const accepted = await confirm({
          title: t('lns.switchDriverTitle'), message: t('lns.switchDriverMessage'),
          confirmLabel: t('lns.switchDriverAction'), kind: 'danger',
        });
        if (!accepted) return;
      }
      if (clearCups) {
        const accepted = await confirm({
          title: t('lns.clearCupsTitle'), message: t('lns.clearCupsMessage'),
          confirmLabel: t('lns.clearCupsAction'), kind: 'danger',
        });
        if (!accepted) return;
      }

      if (plan.kind === 'udp') {
        await api.putLora(plan.body);
        completedWrites += 1;
        setLora((current) => ({
          ...current,
          server_address: plan.body.server_address ?? current.server_address,
          serv_port_up: plan.body.serv_port_up ?? current.serv_port_up,
          serv_port_down: plan.body.serv_port_down ?? current.serv_port_down,
          keepalive_interval: plan.body.keepalive_interval ?? current.keepalive_interval,
          stat_interval: plan.body.stat_interval ?? current.stat_interval,
          push_timeout_ms: plan.body.push_timeout_ms ?? current.push_timeout_ms,
        }));
      } else if (plan.kind === 'mqtt') {
        await api.putBridge(plan.body);
        completedWrites += 1;
        setBridge((current) => ({
          ...current, enabled: true,
          broker_uri: plan.body.broker_uri ?? current.broker_uri,
          client_id: plan.body.client_id ?? current.client_id,
          username: plan.body.username ?? current.username,
          password_set: current.password_set || plan.passwordChanged,
          qos_up: plan.body.qos_up ?? current.qos_up,
          qos_dn: plan.body.qos_dn ?? current.qos_dn,
          keepalive: plan.body.keepalive ?? current.keepalive,
          clean_session: plan.body.clean_session ?? current.clean_session,
          local_port_up: plan.body.local_port_up ?? current.local_port_up,
          local_port_dn: plan.body.local_port_dn ?? current.local_port_dn,
          tls: { ...current.tls, ...plan.body.tls },
        }));
        setMqtt((current) => ({ ...current, password: '' }));
      } else {
        await api.putStation(plan.body);
        completedWrites += 1;
        setStation((current) => ({
          ...current,
          [plan.category]: { ...current[plan.category], uri: plan.endpoint.uri ?? current[plan.category].uri },
        }));
      }

      if (plan.kind !== 'mqtt' && bridge.enabled) {
        await api.putBridge({ enabled: false });
        completedWrites += 1;
        setBridge((current) => ({ ...current, enabled: false }));
      }
      if (clearCups) {
        await api.putStation({ cups: { uri: '' } });
        completedWrites += 1;
        setStation((current) => ({ ...current, effective_mode: 'direct', cups: { ...current.cups, uri: '' } }));
      }
      if (driverChanged) {
        await api.putLora({ uplink_driver: targetDriver });
        pushToast({ kind: 'success', title: t('lns.saved'), message: t('lns.driverRestartHint') });
        return;
      }
      pushToast({ kind: 'success', title: t('lns.saved'), message: t('lns.applied') });
    } catch (error: unknown) {
      pushToast({
        kind: 'error',
        title: t(completedWrites > 0 ? 'lns.partialSaved' : 'lns.saveFailed'),
        message: errorText(error),
      });
    } finally {
      setSaving(false);
      saveLock.current = false;
    }
  };

  const submit = (event: FormEvent<HTMLFormElement>) => { event.preventDefault(); void save(); };
  const category = protocol === 'bs_cups' ? 'cups' : 'tc';
  const activeStation = stationDraft[category];

  return (
    <form className="lns-editor" onSubmit={submit} noValidate>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('lns.intro')}</span></div>
      <div className="gd-split lns-layout">
        <div className="lns-primary">
          <Card title={<span className="card-title-content"><Icon name="cloud" />{t('lns.selectionTitle')}</span>}>
            <div className="wc-form4 lns-selector-grid">
              <Field id="lns-vendor" label={t('lns.vendor')} hint={t(VENDOR_HINT_KEYS[vendor])}>
                <select className="wc-input" value={vendor} disabled={busy} onChange={(event) => changeVendor(event.currentTarget.value as Vendor)}>
                  <option value="thinklink">ThinkLink</option><option value="chirpstack">ChirpStack</option><option value="ttn">TTN</option>
                </select>
              </Field>
              <Field id="lns-protocol" className="span2" label={t('lns.protocol')} hint={t(PROTOCOL_HINT_KEYS[protocol])}>
                <select className="wc-input" value={protocol} disabled={busy} onChange={(event) => setProtocol(event.currentTarget.value as Protocol)}>
                  {protocolsForVendor(vendor).map((item) => <option value={item} key={item}>{PROTOCOL_LABELS[item]}{item === VENDORS[vendor].defaultProtocol ? ` (${t('lns.default')})` : ''}</option>)}
                </select>
              </Field>
              <div className="field lns-driver-field" role="group" aria-labelledby="lns-driver-label">
                <span id="lns-driver-label" className="lns-field-label">{t('lns.uplinkDriver')}</span>
                <div className="lns-driver-value"><StatusPill kind={targetDriver === lora.uplink_driver ? 'neutral' : 'warning'}>{targetDriver === 'station' ? 'BasicStation' : 'Packet Forwarder'}{targetDriver === lora.uplink_driver ? '' : ` · ${t('lns.switchOnSave')}`}</StatusPill></div>
                <span className="field-hint">{t('lns.driverAutomatic')}</span>
              </div>
            </div>
          </Card>

          {protocol === 'udp' ? (
            <Card title={<span className="card-title-content"><Icon name="server" />{t('lns.udpTitle')}</span>}>
              <div className="wc-form4">
                <Field id="lns-udp-server" className="span2" label={t('lns.serverAddress')} required><input className="wc-input" value={udp.server} disabled={busy} onChange={(event) => setUdp({ ...udp, server: event.currentTarget.value })} /></Field>
                <Field id="lns-udp-up" label={t('lns.upPort')} required><input className="wc-input" inputMode="numeric" value={udp.up} disabled={busy} onChange={(event) => setUdp({ ...udp, up: event.currentTarget.value })} /></Field>
                <Field id="lns-udp-down" label={t('lns.downPort')} required><input className="wc-input" inputMode="numeric" value={udp.down} disabled={busy} onChange={(event) => setUdp({ ...udp, down: event.currentTarget.value })} /></Field>
                <Field id="lns-udp-keepalive" label={t('lns.keepalive')}><input className="wc-input" inputMode="numeric" value={udp.keepalive} disabled={busy} onChange={(event) => setUdp({ ...udp, keepalive: event.currentTarget.value })} /></Field>
                <Field id="lns-udp-stat" label={t('lns.statInterval')}><input className="wc-input" inputMode="numeric" value={udp.stat} disabled={busy} onChange={(event) => setUdp({ ...udp, stat: event.currentTarget.value })} /></Field>
                <Field id="lns-udp-timeout" label={t('lns.pushTimeout')}><input className="wc-input" inputMode="numeric" value={udp.timeout} disabled={busy} onChange={(event) => setUdp({ ...udp, timeout: event.currentTarget.value })} /></Field>
              </div>
            </Card>
          ) : protocol === 'tkl_mqtt' ? (
            <Card title={<span className="card-title-content"><Icon name="cloud" />{t('lns.mqttTitle')}</span>}>
              <div className="wc-callout info" role="note"><Icon name="info" /><span>{t('lns.mqttCallout')}</span></div>
              <div className="wc-form4 lns-panel-grid">
                <Field id="lns-mqtt-broker" className="span2" label={t('lns.brokerAddress')} required><input className="wc-input" value={mqtt.broker} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, broker: event.currentTarget.value })} /></Field>
                <Field id="lns-mqtt-client" label={t('lns.clientId')}><input className="wc-input" value={mqtt.clientId} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, clientId: event.currentTarget.value })} /></Field>
                <Field id="lns-mqtt-user" label={t('lns.username')}><input className="wc-input" value={mqtt.username} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, username: event.currentTarget.value })} /></Field>
                <Field id="lns-mqtt-password" label={t('lns.password')} hint={t(bridge.password_set ? 'lns.passwordKeep' : 'lns.notConfigured')}><input className="wc-input" type="password" autoComplete="new-password" value={mqtt.password} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, password: event.currentTarget.value })} /></Field>
                <Field id="lns-mqtt-keepalive" label={t('lns.keepalive')} error={mqttKeepaliveError}><input className="wc-input" inputMode="numeric" value={mqtt.keepalive} disabled={busy} onChange={(event) => { setMqtt({ ...mqtt, keepalive: event.currentTarget.value }); setMqttKeepaliveError(null); }} /></Field>
                <Field id="lns-mqtt-qos-up" label={t('lns.qosUp')}><select className="wc-input" value={mqtt.qosUp} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, qosUp: Number(event.currentTarget.value) as 0 | 1 })}><option value={0}>QoS 0</option><option value={1}>QoS 1</option></select></Field>
                <Field id="lns-mqtt-qos-down" label={t('lns.qosDown')}><select className="wc-input" value={mqtt.qosDown} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, qosDown: Number(event.currentTarget.value) as 0 | 1 })}><option value={0}>QoS 0</option><option value={1}>QoS 1</option></select></Field>
                <Field id="lns-mqtt-port-up" label={t('lns.localUpPort')}><input className="wc-input" inputMode="numeric" value={mqtt.portUp} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, portUp: event.currentTarget.value })} /></Field>
                <Field id="lns-mqtt-port-down" label={t('lns.localDownPort')}><input className="wc-input" inputMode="numeric" value={mqtt.portDown} disabled={busy} onChange={(event) => setMqtt({ ...mqtt, portDown: event.currentTarget.value })} /></Field>
              </div>
              <div className="wc-hline" /><h3 className="lns-section-title">{t('lns.sessionTls')}</h3>
              <div className="lns-switches">
                <Switch checked={mqtt.cleanSession} disabled={busy} onChange={(checked) => setMqtt({ ...mqtt, cleanSession: checked })} label={t('lns.cleanSession')} />
                <Switch checked={mqtt.useBundle} disabled={busy} onChange={(checked) => setMqtt({ ...mqtt, useBundle: checked })} label={t('lns.useBundle')} />
                <Switch checked={mqtt.clientAuth} disabled={busy} onChange={(checked) => setMqtt({ ...mqtt, clientAuth: checked })} label={t('lns.clientAuth')} />
              </div>
              <div className="wc-form4 lns-certificates">
                {!mqtt.useBundle ? <CertificateField scope="bridge" kind="ca" label={t('lns.caCertificate')} present={bridge.tls.ca_present} busy={busy} onChanged={updateCertificate} /> : null}
                {mqtt.clientAuth ? <CertificateField scope="bridge" kind="cert" label={t('lns.clientCertificate')} present={bridge.tls.cert_present} busy={busy} onChanged={updateCertificate} /> : null}
                {mqtt.clientAuth ? <CertificateField scope="bridge" kind="key" label={t('lns.clientKey')} present={bridge.tls.key_present} busy={busy} onChanged={updateCertificate} /> : null}
              </div>
            </Card>
          ) : (
            <Card title={<span className="card-title-content"><Icon name="lock" />{t(category === 'cups' ? 'lns.cupsTitle' : 'lns.stationTitle')}</span>}>
              <div className="wc-callout warn" role="note"><Icon name="alert" /><span>{t('lns.stationCallout')}</span></div>
              <div className="wc-form4 lns-panel-grid">
                <Field id="lns-station-uri" className="span2" label={t(category === 'cups' ? 'lns.cupsAddress' : 'lns.lnsAddress')} required hint={t(category === 'cups' ? 'lns.httpsRequired' : 'lns.wssRequired')} error={stationErrors.uri}><input className="wc-input" value={activeStation.uri} disabled={busy} onChange={(event) => { setStationDraft({ ...stationDraft, [category]: { ...activeStation, uri: event.currentTarget.value } }); setStationErrors((current) => ({ ...current, uri: undefined })); }} /></Field>
                <Field id="lns-station-auth" label={t('lns.authMethod')}><select className="wc-input" value={activeStation.auth} disabled={busy} onChange={(event) => { setStationDraft({ ...stationDraft, [category]: { ...activeStation, auth: event.currentTarget.value as 'token' | 'cert' } }); setStationErrors({}); }}><option value="token">{t('lns.tokenApiKey')}</option><option value="cert">{t('lns.clientCertificate')}</option></select></Field>
                <div className="field lns-credential-status"><span className="lns-field-label">{t('lns.currentCredentials')}</span><span className="field-hint">trust {station[category].trust_set ? t('lns.configured') : t('lns.notConfigured')} · crt {station[category].crt_set ? t('lns.configured') : t('lns.notConfigured')} · key {station[category].key_set ? t('lns.configured') : t('lns.notConfigured')}</span></div>
                <Field id="lns-station-trust" className="span2" label={t('lns.trustPem')} hint={t('lns.blankKeepsCredential')} error={stationErrors.trust}><textarea className="wc-input" value={activeStation.trust} disabled={busy} onDragOver={(event) => event.preventDefault()} onDrop={(event) => void dropCredential(event, category, 'trust')} onChange={(event) => { setStationDraft({ ...stationDraft, [category]: { ...activeStation, trust: event.currentTarget.value } }); setStationErrors((current) => ({ ...current, trust: undefined })); }} /></Field>
                {activeStation.auth === 'cert' ? <Field id="lns-station-crt" className="span2" label={t('lns.clientCertificate')} hint={t('lns.blankKeepsCredential')} error={stationErrors.crt}><textarea className="wc-input" value={activeStation.crt} disabled={busy} onDragOver={(event) => event.preventDefault()} onDrop={(event) => void dropCredential(event, category, 'crt')} onChange={(event) => { setStationDraft({ ...stationDraft, [category]: { ...activeStation, crt: event.currentTarget.value } }); setStationErrors((current) => ({ ...current, crt: undefined })); }} /></Field> : null}
                <Field id="lns-station-key" className="span2" label={activeStation.auth === 'cert' ? t('lns.clientKey') : t('lns.tokenKey')} hint={t('lns.blankKeepsCredential')} error={stationErrors.key}><textarea className="wc-input" value={activeStation.key} disabled={busy} onDragOver={(event) => event.preventDefault()} onDrop={(event) => void dropCredential(event, category, 'key')} onChange={(event) => { setStationDraft({ ...stationDraft, [category]: { ...activeStation, key: event.currentTarget.value } }); setStationErrors((current) => ({ ...current, key: undefined })); }} /></Field>
              </div>
            </Card>
          )}

          <div className="wc-formbar lns-action-bar">
            <button className="wc-btn primary" type="submit" disabled={busy}>{saving ? t('common.state.saving') : t('lns.saveApply')}</button>
            <span className="field-hint">{targetDriver === lora.uplink_driver ? t('lns.applyHint') : t('lns.driverRestartHint')}</span>
          </div>
        </div>
        <aside className="gd-side"><EffectivePanel lora={lora} bridge={bridge} station={station} /><BridgeStatusPanel /></aside>
      </div>
    </form>
  );
}

export function LnsPage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource(async (signal) => {
    const [lora, bridge, station] = await Promise.all([
      api.getLora(signal), api.getBridge(signal), api.getStation(signal),
    ]);
    return { lora, bridge, station };
  }, { timeoutMs: 10_000, isEmpty: (data) => !data.lora || !data.bridge || !data.station });

  return (
    <div className="network-config-page lns-page">
      <h1 className="page-heading">{t('lns.pageTitle')}</h1>
      <AsyncState state={resource}>{(data) => <LnsConfiguration initial={data} />}</AsyncState>
    </div>
  );
}
