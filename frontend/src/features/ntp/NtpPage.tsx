import { useState, type ReactNode } from 'react';

import { useApi } from '../../api/context';
import type { NtpConfig } from '../../api/types';
import { Card, Field } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource, type AsyncResourceState } from '../../hooks/useAsyncResource';
import { useI18n } from '../../i18n/I18nProvider';
import { ntpServersToSave, validateNtpFields, type NtpFieldError, type NtpFieldErrors, type NtpFields } from './validation';
import { DEFAULT_TIMEZONE, TIMEZONES } from './timezones';

function technicalDetail(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

function fieldsOf(servers: readonly string[]): NtpFields {
  return [servers[0] ?? '', servers[1] ?? '', servers[2] ?? ''];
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

const FIELD_KEYS = ['ntp.primary', 'ntp.backup1', 'ntp.backup2'] as const;

function errorText(error: NtpFieldError, t: ReturnType<typeof useI18n>['t']): string {
  if (error === 'required') return t('validation.required');
  if (error === 'duplicate') return t('ntp.duplicate');
  return t('ntp.invalidHost');
}

function NtpConfiguration({ initial }: { initial: NtpConfig }) {
  const api = useApi();
  const { t } = useI18n();
  const { pushToast } = useToast();
  const initialFields = fieldsOf(initial.servers);
  const [snapshot, setSnapshot] = useState<NtpFields>(initialFields);
  const [fields, setFields] = useState<NtpFields>(initialFields);
  const [timezoneSnapshot, setTimezoneSnapshot] = useState(initial.timezone || DEFAULT_TIMEZONE);
  const [timezone, setTimezone] = useState(initial.timezone || DEFAULT_TIMEZONE);
  const [errors, setErrors] = useState<NtpFieldErrors>({});
  const [saving, setSaving] = useState(false);

  const update = (index: 0 | 1 | 2, value: string) => {
    setFields((current) => {
      const next = [...current] as [string, string, string];
      next[index] = value;
      return next;
    });
    if (errors[index]) {
      setErrors((current) => {
        const next = { ...current };
        delete next[index];
        return next;
      });
    }
  };

  const save = async () => {
    const nextErrors = validateNtpFields(fields);
    setErrors(nextErrors);
    if (Object.keys(nextErrors).length > 0) return;

    setSaving(true);
    try {
      const servers = ntpServersToSave(fields);
      await api.putNtp({ servers, timezone });
      const saved = fieldsOf(servers);
      setSnapshot(saved);
      setFields(saved);
      setTimezoneSnapshot(timezone);
      pushToast({ kind: 'success', title: t('ntp.saved'), message: t('ntp.savedHint') });
    } catch (error: unknown) {
      const detail = technicalDetail(error);
      pushToast({
        kind: 'error',
        title: t('ntp.saveFailed'),
        message: detail
          ? <><span>{t('async.error.message')}</span><span className="toast-technical-detail">{t('async.technicalDetails')}: {detail}</span></>
          : t('async.error.message'),
      });
    } finally {
      setSaving(false);
    }
  };

  return (
    <Card title={<span className="card-title-content"><Icon name="clock" />{t('ntp.serversTitle')}</span>}>
      <div className="wc-form4">
        {FIELD_KEYS.map((labelKey, index) => {
          const field = index as 0 | 1 | 2;
          const error = errors[field];
          return (
            <Field
              key={labelKey}
              id={`ntp-server-${field}`}
              className="span2"
              label={t(labelKey)}
              required={field === 0}
              error={error ? errorText(error, t) : undefined}
            >
              <input
                className="wc-input"
                value={fields[field]}
                disabled={saving}
                spellCheck={false}
                onChange={(event) => update(field, event.currentTarget.value)}
              />
            </Field>
          );
        })}
        <Field id="ntp-timezone" className="span2" label={t('ntp.timezone')} hint={t('ntp.timezoneHint')}>
          <select className="wc-select" value={timezone} disabled={saving} onChange={(event) => setTimezone(event.currentTarget.value)}>
            {TIMEZONES.map((zone) => <option key={zone.value} value={zone.value}>{zone.label}</option>)}
          </select>
        </Field>
      </div>
      <div className="wc-formbar">
        <button className="wc-btn ghost" type="button" disabled={saving} onClick={() => { setFields(snapshot); setTimezone(timezoneSnapshot); setErrors({}); }}>
          {t('common.actions.reset')}
        </button>
        <button className="wc-btn primary" type="button" disabled={saving} onClick={() => void save()}>
          {saving ? t('common.state.saving') : t('common.actions.save')}
        </button>
        <span className="field-hint">{t('ntp.hint')}</span>
      </div>
    </Card>
  );
}

export function NtpPage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource((signal) => api.getNtp(signal), {
    timeoutMs: 10_000,
    isEmpty: (config) => !config.servers,
  });

  return (
    <div className="network-config-page ntp-page">
      <h1 className="page-heading">{t('ntp.pageTitle')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('ntp.intro')}</span></div>
      <ResourceFrame state={resource} failureTitle={t('async.error.title')}>
        {(config) => <NtpConfiguration key={`${config.servers.join('|')}|${config.timezone}`} initial={config} />}
      </ResourceFrame>
    </div>
  );
}
