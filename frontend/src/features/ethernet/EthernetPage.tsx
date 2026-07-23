import { useState, type ReactNode } from 'react';

import { useApi } from '../../api/context';
import type { EthernetConfig, EthernetUpdate } from '../../api/types';
import { useGatewayStatus } from '../../app/StatusProvider';
import { useConfirm } from '../../components/Dialog';
import { Card, Field, InfoGrid, InfoItem, StatusPill, Switch } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource, type AsyncResourceState } from '../../hooks/useAsyncResource';
import { useI18n, type I18nContextValue } from '../../i18n/I18nProvider';
import { SharedGatewayStatus } from '../network/SharedGatewayStatus';
import { isContiguousMask, isIPv4, sameSubnet } from '../network/validation';

type EthernetField =
  | 'static_ip'
  | 'static_netmask'
  | 'static_gateway'
  | 'static_dns_main'
  | 'static_dns_backup';
type EthernetErrors = Partial<Record<EthernetField, string>>;

function technicalDetail(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

function ResourceFrame<T>({
  state,
  failureTitle,
  children,
}: {
  state: AsyncResourceState<T>;
  failureTitle: string;
  children: (data: T) => ReactNode;
}) {
  const { t } = useI18n();
  if (state.status === 'success') return <>{children(state.data)}</>;
  if (state.status === 'loading') return <div className="async-state" role="status">{t('async.loading')}</div>;
  if (state.status === 'empty') {
    return <div className="async-state" role="status"><h3>{t('async.empty.title')}</h3><p>{t('async.empty.message')}</p></div>;
  }
  const detail = state.status === 'error' ? technicalDetail(state.error) : null;
  return (
    <div className="async-state" role="alert">
      <h3>{state.status === 'timeout' ? t('async.timeout.title') : failureTitle}</h3>
      <p>{state.status === 'timeout' ? t('async.timeout.message') : t('async.error.message')}</p>
      {detail ? <details className="technical-details"><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}
      <button type="button" onClick={state.retry}>{t('common.actions.retry')}</button>
    </div>
  );
}

function validateStatic(config: EthernetConfig, t: I18nContextValue['t']): EthernetErrors {
  const errors: EthernetErrors = {};
  if (!isIPv4(config.static_ip)) errors.static_ip = t('validation.invalidIp');
  if (!isIPv4(config.static_netmask)) errors.static_netmask = t('validation.invalidMask');
  else if (!isContiguousMask(config.static_netmask)) errors.static_netmask = t('ethernet.invalidMask');
  if (!isIPv4(config.static_gateway)) errors.static_gateway = t('validation.invalidIp');
  if (!isIPv4(config.static_dns_main)) errors.static_dns_main = t('validation.invalidIp');
  if (config.static_dns_backup && !isIPv4(config.static_dns_backup)) {
    errors.static_dns_backup = t('validation.invalidIp');
  }
  if (
    !errors.static_ip
    && !errors.static_netmask
    && !errors.static_gateway
    && !sameSubnet(config.static_ip, config.static_gateway, config.static_netmask)
  ) {
    errors.static_gateway = t('ethernet.differentSubnet');
  }
  return errors;
}

function EthernetConfiguration({ initialConfig }: { initialConfig: EthernetConfig }) {
  const api = useApi();
  const gatewayStatus = useGatewayStatus();
  const { t } = useI18n();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const [snapshot, setSnapshot] = useState(initialConfig);
  const [form, setForm] = useState(initialConfig);
  const [errors, setErrors] = useState<EthernetErrors>({});
  const [saving, setSaving] = useState(false);
  const [powerBusy, setPowerBusy] = useState(false);
  const ethernet = gatewayStatus.status?.ethernet;

  const update = <K extends keyof EthernetConfig>(key: K, value: EthernetConfig[K]) => {
    setForm((current) => ({ ...current, [key]: value }));
    if (key in errors) setErrors((current) => ({ ...current, [key]: undefined }));
  };

  const power = async (action: 'off' | 'cycle') => {
    const off = action === 'off';
    const accepted = await confirm({
      title: t(off ? 'ethernet.confirmPowerOffTitle' : 'ethernet.confirmPowerCycleTitle'),
      message: t(off ? 'ethernet.confirmPowerOffMessage' : 'ethernet.confirmPowerCycleMessage'),
      confirmLabel: t(off ? 'ethernet.confirmPowerOffAction' : 'ethernet.confirmPowerCycleAction'),
      kind: 'danger',
      action: async () => {
        setPowerBusy(true);
        try {
          await api.ethernetPower(action);
          if (action === 'off') {
            setSnapshot((current) => ({ ...current, power_on: false }));
            setForm((current) => ({ ...current, power_on: false }));
          }
        } catch (error: unknown) {
          const detail = technicalDetail(error);
          pushToast({
            kind: 'error',
            title: t('ethernet.powerFailed'),
            message: detail ? <><span>{t('async.error.message')}</span><span className="toast-technical-detail">{t('async.technicalDetails')}: {detail}</span></> : t('async.error.message'),
          });
          throw new Error(t('async.error.message'));
        } finally {
          setPowerBusy(false);
        }
      },
    });
    if (accepted) pushToast({ kind: 'success', title: t(off ? 'ethernet.poweredOff' : 'ethernet.poweredOn') });
  };

  const save = async () => {
    const nextErrors = form.is_dhcp ? {} : validateStatic(form, t);
    setErrors(nextErrors);
    if (Object.keys(nextErrors).length > 0) return;

    if (!form.is_dhcp && (snapshot.is_dhcp || form.static_ip !== snapshot.static_ip)) {
      const accepted = await confirm({
        title: t('ethernet.confirmStaticTitle'),
        message: <>{t('ethernet.confirmStaticMessage')} <strong className="mono">{form.static_ip}</strong> · <span className="mono">192.168.4.1</span></>,
        confirmLabel: t('ethernet.confirmStaticAction'),
        kind: 'danger',
      });
      if (!accepted) return;
    }

    if (!form.power_on && snapshot.power_on) {
      const accepted = await confirm({
        title: t('ethernet.confirmSavePowerOffTitle'),
        message: t('ethernet.confirmPowerOffMessage'),
        confirmLabel: t('ethernet.confirmSavePowerOffAction'),
        kind: 'danger',
      });
      if (!accepted) return;
    }

    const body: EthernetUpdate = form.is_dhcp
      ? { is_dhcp: true, power_on: form.power_on }
      : {
          is_dhcp: false,
          static_ip: form.static_ip,
          static_netmask: form.static_netmask,
          static_gateway: form.static_gateway,
          static_dns_main: form.static_dns_main,
          static_dns_backup: form.static_dns_backup || form.static_dns_main,
          power_on: form.power_on,
        };

    setSaving(true);
    try {
      await api.putEthernet(body);
      const saved = { ...form, static_dns_backup: body.static_dns_backup ?? form.static_dns_backup };
      setSnapshot(saved);
      setForm(saved);
      pushToast({ kind: 'success', title: t('ethernet.saved'), message: t('ethernet.saveHint') });
    } catch (error: unknown) {
      pushToast({
        kind: 'error',
        title: t('ethernet.saveFailed'),
        message: technicalDetail(error) ? <><span>{t('async.error.message')}</span><span className="toast-technical-detail">{t('async.technicalDetails')}: {technicalDetail(error)}</span></> : t('async.error.message'),
      });
    } finally {
      setSaving(false);
    }
  };

  return (
    <div className="gd-split ethernet-layout">
      <Card>
        <div className="ethernet-power-row">
          <Switch
            checked={form.power_on}
            onChange={(checked) => update('power_on', checked)}
            label={<span><strong>{t('ethernet.powerLabel')}</strong><small>{t('ethernet.powerDescription')}</small></span>}
            disabled={saving || powerBusy}
          />
          <div className="gd-inline ethernet-power-actions">
            <button className="wc-btn ghost sm" type="button" disabled={powerBusy || saving} onClick={() => void power('cycle')}>
              <Icon name="refresh" />{t('ethernet.powerCycle')}
            </button>
            <button className="wc-btn danger sm" type="button" disabled={powerBusy || saving} onClick={() => void power('off')}>
              {t('ethernet.powerOff')}
            </button>
          </div>
        </div>
        <p className="field-hint">{t('ethernet.powerHelp')}</p>
        <div className="wc-hline" />

        <h2 className="wc-sec-title">{t('ethernet.ipMethod')}</h2>
        <div className="wc-seg" role="group" aria-label={t('ethernet.ipMethod')}>
          <button type="button" className={`wc-seg-opt${form.is_dhcp ? ' active' : ''}`} aria-pressed={form.is_dhcp} disabled={saving} onClick={() => update('is_dhcp', true)}>
            <span className="rd" aria-hidden="true" />
            <span className="t">{t('ethernet.dhcpTitle')} <span className="rec">{t('ethernet.recommended')}</span></span>
            <span className="d">{t('ethernet.dhcpDescription')}</span>
          </button>
          <button type="button" className={`wc-seg-opt${form.is_dhcp ? '' : ' active'}`} aria-pressed={!form.is_dhcp} disabled={saving} onClick={() => update('is_dhcp', false)}>
            <span className="rd" aria-hidden="true" />
            <span className="t">{t('ethernet.staticTitle')}</span>
            <span className="d">{t('ethernet.staticDescription')}</span>
          </button>
        </div>
        <p className="field-hint">{t('ethernet.dhcpHint')}</p>

        {form.is_dhcp ? (
          <div className="ethernet-dhcp">
            <div className="wc-callout"><Icon name="info" /><span>{
              gatewayStatus.loading
                ? t('async.loading')
                : gatewayStatus.error
                  ? t('async.error.message')
                  : !gatewayStatus.status || !ethernet
                    ? t('common.unknown')
                    : ethernet.connected
                      ? t('ethernet.dhcpAssigned')
                      : t('ethernet.dhcpDisconnected')
            }</span></div>
            {ethernet?.connected ? (
              <InfoGrid className="wc-readback" aria-label="DHCP">
                <InfoItem label={t('ethernet.assignedIp')} value={ethernet.ip ?? '—'} />
                <InfoItem label={t('ethernet.netmask')} value={ethernet.netmask ?? '—'} />
                <InfoItem label={t('ethernet.gateway')} value={ethernet.gateway ?? '—'} />
                <InfoItem label={t('ethernet.dns')} value={ethernet.dns_main ?? '—'} />
              </InfoGrid>
            ) : null}
          </div>
        ) : (
          <div className="ethernet-static">
            <div className="wc-form4">
              <Field id="ethernet-ip" label={t('ethernet.ipAddress')} required error={errors.static_ip}>
                <input className="wc-input" value={form.static_ip} disabled={saving} onChange={(event) => update('static_ip', event.currentTarget.value)} />
              </Field>
              <Field id="ethernet-mask" label={t('ethernet.netmask')} required error={errors.static_netmask}>
                <input className="wc-input" value={form.static_netmask} disabled={saving} onChange={(event) => update('static_netmask', event.currentTarget.value)} />
              </Field>
              <Field id="ethernet-gateway" label={t('ethernet.gateway')} required error={errors.static_gateway}>
                <input className="wc-input" value={form.static_gateway} disabled={saving} onChange={(event) => update('static_gateway', event.currentTarget.value)} />
              </Field>
              <span aria-hidden="true" />
              <Field id="ethernet-dns-primary" label={t('ethernet.dnsPrimary')} required error={errors.static_dns_main}>
                <input className="wc-input" value={form.static_dns_main} disabled={saving} onChange={(event) => update('static_dns_main', event.currentTarget.value)} />
              </Field>
              <Field id="ethernet-dns-backup" label={t('ethernet.dnsBackup')} error={errors.static_dns_backup}>
                <input className="wc-input" value={form.static_dns_backup} disabled={saving} onChange={(event) => update('static_dns_backup', event.currentTarget.value)} />
              </Field>
            </div>
            <div className="wc-callout warn"><Icon name="alert" /><span><strong>{t('ethernet.staticRiskTitle')}</strong> {t('ethernet.staticRiskMessage')}</span></div>
          </div>
        )}

        <div className="wc-formbar">
          <button className="wc-btn ghost" type="button" disabled={saving} onClick={() => { setForm(snapshot); setErrors({}); }}>
            {t('common.actions.reset')}
          </button>
          <button className="wc-btn primary" type="button" disabled={saving} onClick={() => void save()}>
            {saving ? t('common.state.saving') : t('common.actions.save')}
          </button>
          <span className="field-hint">{t('ethernet.saveHint')}</span>
        </div>
      </Card>

      <Card title={<span className="card-title-content"><Icon name="globe" />{t('ethernet.current')}</span>}>
        <SharedGatewayStatus value={ethernet}>{(current) => <>
          <p className="network-ip-label">{t('ethernet.currentIp')}</p>
          <p className="gd-big">{current.connected ? current.ip ?? '—' : t('ethernet.disconnected')}</p>
          <div className="gd-row"><span className="k">{t('ethernet.link')}</span><span className="v"><StatusPill kind={current.link_up ? 'success' : 'warning'}>{current.link_up ? t('ethernet.connected') : t('ethernet.disconnected')}</StatusPill></span></div>
          <div className="gd-row"><span className="k">{t('ethernet.power')}</span><span className="v">{current.power_on ? t('ethernet.poweredOn') : t('ethernet.poweredOff')}</span></div>
          <div className="gd-row"><span className="k">{t('ethernet.method')}</span><span className="v">{current.is_dhcp === undefined ? t('common.unknown') : t(current.is_dhcp ? 'network.autoDhcp' : 'network.manualStatic')}</span></div>
          <div className="gd-row"><span className="k">{t('ethernet.netmask')}</span><span className="v">{current.netmask ?? '—'}</span></div>
          <div className="gd-row"><span className="k">{t('ethernet.gateway')}</span><span className="v">{current.gateway ?? '—'}</span></div>
          <div className="gd-row"><span className="k">{t('ethernet.dnsPrimary')}</span><span className="v">{current.dns_main ?? '—'}</span></div>
          <div className="gd-row"><span className="k">{t('ethernet.dnsBackup')}</span><span className="v">{current.dns_backup ?? '—'}</span></div>
          <div className="gd-row"><span className="k">{t('ethernet.mac')}</span><span className="v">{current.mac ?? '—'}</span></div>
        </>}</SharedGatewayStatus>
      </Card>
    </div>
  );
}

export function EthernetPage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource((signal) => api.getEthernet(signal), {
    timeoutMs: 10_000,
    isEmpty: (config) => !config,
  });

  return (
    <div className="network-config-page ethernet-page">
      <h1 className="page-heading">{t('network.ethernetTitle')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('ethernet.intro')}</span></div>
      <ResourceFrame state={resource} failureTitle={t('async.error.title')}>
        {(config) => <EthernetConfiguration key={`${config.is_dhcp}-${config.static_ip}`} initialConfig={config} />}
      </ResourceFrame>
    </div>
  );
}
