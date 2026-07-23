import { useMemo, useRef, useState, type FormEvent } from 'react';

import { useApi } from '../../api/context';
import type {
  ApplyResult,
  LoraConfig,
  LoraStandardChannel,
  LoraUpdate,
  RestartType,
  UplinkDriver,
} from '../../api/types';
import { AsyncState } from '../../components/AsyncState';
import { useConfirm } from '../../components/Dialog';
import { Card, Field, StatusPill, Switch } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import { useI18n, type I18nContextValue } from '../../i18n/I18nProvider';
import {
  EXTENDED_PLAN,
  matchPlan,
  normalizeRegion,
  plansFor,
  validateFrequencies,
  validateRadioMapping,
  type FrequencyPlan,
} from './plans';

interface RadioForm {
  chan_freqs: string[];
  chan_radios: number[];
  chan_Lora_std: Omit<LoraStandardChannel, 'if'> & { if: string };
  beacon_period: string;
  beacon_freq_hz: string;
  beacon_datarate: string;
  beacon_bw_hz: string;
  beacon_power: string;
  beacon_infodesc: string;
}

type BeaconField = Exclude<keyof RadioForm, 'chan_freqs' | 'chan_radios' | 'chan_Lora_std'>;
type NumericField = 'standardIf' | BeaconField;
type NumericErrorKey = 'radio.validation.integerFormat' | 'radio.validation.safeInteger';

interface ParsedRadioForm {
  chan_freqs: number[];
  standardIf: number;
  beacons: Record<BeaconField, number>;
}

interface DraftValidation {
  parsed: ParsedRadioForm | null;
  frequencyErrors: Array<NumericErrorKey | null>;
  fieldErrors: Partial<Record<NumericField, NumericErrorKey>>;
  frequencyError: string | null;
}

const DEFAULT_STANDARD: LoraStandardChannel = {
  enable: false,
  radio: 1,
  if: 0,
  bandwidth: 250_000,
  spread_factor: 7,
};

const DEFAULT_BEACONS: Readonly<Record<BeaconField, number>> = {
  beacon_period: 0,
  beacon_freq_hz: 869_525_000,
  beacon_datarate: 9,
  beacon_bw_hz: 125_000,
  beacon_power: 14,
  beacon_infodesc: 0,
};

function runtimeInteger(value: unknown, fallback: number): number {
  return typeof value === 'number' && Number.isSafeInteger(value) ? value : fallback;
}

function integerDraft(value: unknown, fallback: number): string {
  return String(runtimeInteger(value, fallback));
}

function parseIntegerDraft(value: string): { value: number; error: null } | { value: null; error: NumericErrorKey } {
  if (!/^-?\d+$/.test(value)) return { value: null, error: 'radio.validation.integerFormat' };
  const parsed = Number(value);
  if (!Number.isSafeInteger(parsed)) return { value: null, error: 'radio.validation.safeInteger' };
  return { value: parsed, error: null };
}

function trustedOption(value: string, options: readonly number[], fallback: number): number {
  return options.find((option) => String(option) === value) ?? fallback;
}

function toForm(config: LoraConfig): RadioForm {
  const runtimeConfig = config as Partial<LoraConfig>;
  const standard = runtimeConfig.chan_Lora_std as Partial<LoraStandardChannel> | undefined;
  const sourceFrequencies = Array.isArray(runtimeConfig.chan_freqs) ? runtimeConfig.chan_freqs : [];
  return {
    chan_freqs: Array.from({ length: 8 }, (_, index) => integerDraft(sourceFrequencies[index], 0)),
    chan_radios: Array.isArray(runtimeConfig.chan_radios) ? [...runtimeConfig.chan_radios] : [],
    chan_Lora_std: {
      enable: typeof standard?.enable === 'boolean' ? standard.enable : DEFAULT_STANDARD.enable,
      radio: runtimeInteger(standard?.radio, DEFAULT_STANDARD.radio),
      if: integerDraft(standard?.if, DEFAULT_STANDARD.if),
      bandwidth: runtimeInteger(standard?.bandwidth, DEFAULT_STANDARD.bandwidth),
      spread_factor: runtimeInteger(standard?.spread_factor, DEFAULT_STANDARD.spread_factor),
    },
    beacon_period: integerDraft(runtimeConfig.beacon_period, DEFAULT_BEACONS.beacon_period),
    beacon_freq_hz: integerDraft(runtimeConfig.beacon_freq_hz, DEFAULT_BEACONS.beacon_freq_hz),
    beacon_datarate: integerDraft(runtimeConfig.beacon_datarate, DEFAULT_BEACONS.beacon_datarate),
    beacon_bw_hz: integerDraft(runtimeConfig.beacon_bw_hz, DEFAULT_BEACONS.beacon_bw_hz),
    beacon_power: integerDraft(runtimeConfig.beacon_power, DEFAULT_BEACONS.beacon_power),
    beacon_infodesc: integerDraft(runtimeConfig.beacon_infodesc, DEFAULT_BEACONS.beacon_infodesc),
  };
}

function cloneForm(form: RadioForm): RadioForm {
  return {
    ...form,
    chan_freqs: [...form.chan_freqs],
    chan_radios: [...form.chan_radios],
    chan_Lora_std: { ...form.chan_Lora_std },
  };
}

function parseFrequencyDrafts(drafts: readonly string[]): number[] | null {
  const frequencies: number[] = [];
  for (const draft of drafts) {
    const parsed = parseIntegerDraft(draft);
    if (parsed.error) return null;
    frequencies.push(parsed.value);
  }
  return frequencies;
}

function validateDrafts(form: RadioForm, region: string): DraftValidation {
  const mappingError = validateRadioMapping(form.chan_radios);
  const frequencyErrors: Array<NumericErrorKey | null> = [];
  const frequencies: number[] = [];
  for (const draft of form.chan_freqs) {
    const result = parseIntegerDraft(draft);
    frequencyErrors.push(result.error);
    if (result.value !== null) frequencies.push(result.value);
  }

  const standardIf = parseIntegerDraft(form.chan_Lora_std.if);
  const fieldErrors: Partial<Record<NumericField, NumericErrorKey>> = {};
  if (standardIf.error) fieldErrors.standardIf = standardIf.error;

  const beacons = {} as Record<BeaconField, number>;
  for (const key of Object.keys(DEFAULT_BEACONS) as BeaconField[]) {
    const result = parseIntegerDraft(form[key]);
    if (result.error) fieldErrors[key] = result.error;
    else beacons[key] = result.value;
  }

  const hasFrequencyDraftError = frequencyErrors.some(Boolean);
  const frequencyError = mappingError ?? (
    hasFrequencyDraftError ? null : validateFrequencies(frequencies, region, form.chan_radios)
  );
  const hasFieldError = Object.keys(fieldErrors).length > 0;
  return {
    parsed: hasFrequencyDraftError || hasFieldError || frequencyError || standardIf.value === null
      ? null
      : { chan_freqs: frequencies, standardIf: standardIf.value, beacons },
    frequencyErrors,
    fieldErrors,
    frequencyError,
  };
}

function resultIndicatesStation(result: ApplyResult): boolean {
  const note = result.note?.toLowerCase();
  return note?.includes('station') === true || note?.includes('lns') === true;
}

function technicalDetail(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

function translatedFrequencyError(error: string | null, t: I18nContextValue['t']): string | null {
  switch (error) {
    case 'radio.validation.eightRequired':
    case 'radio.validation.finite':
    case 'radio.validation.safeInteger':
    case 'radio.validation.ascending':
    case 'radio.validation.regionBand':
    case 'radio.validation.hardwareBand':
    case 'radio.validation.radio1Span':
    case 'radio.validation.radio0Span':
    case 'radio.validation.radioMapping':
      return t(error);
    default:
      return error;
  }
}

function translatedNumericError(error: NumericErrorKey | undefined | null, t: I18nContextValue['t']): string | null {
  if (error === 'radio.validation.integerFormat' || error === 'radio.validation.safeInteger') return t(error);
  return null;
}

function planLabel(plan: FrequencyPlan, region: string, t: I18nContextValue['t']): string {
  const decimals = region === 'EU868' || region === 'EU433' || region === 'IN865' ? 3 : 1;
  const range = `${(plan.freqs[0]! / 1_000_000).toFixed(decimals)}–${(plan.freqs[7]! / 1_000_000).toFixed(decimals)} MHz`;
  if (region === 'CN470' || region === 'US915' || region === 'AU915') {
    const band = plan.id.slice(plan.id.lastIndexOf('-') + 1);
    return `${t('radio.subband')} ${band} (${range})`;
  }
  if (region === 'AS923') return `${plan.id} (${range})`;
  return `${region} ${t(EXTENDED_PLAN[region] ? 'radio.extendedPlan' : 'radio.defaultPlan')} (${range})`;
}

function ErrorToastMessage({ error }: { error: unknown }) {
  const { t } = useI18n();
  const detail = technicalDetail(error);
  return detail ? (
    <>
      <span>{t('async.error.message')}</span>
      <span className="toast-technical-detail">{t('async.technicalDetails')}: {detail}</span>
    </>
  ) : <>{t('async.error.message')}</>;
}

function RadioConfiguration({ initialConfig }: { initialConfig: LoraConfig }) {
  const api = useApi();
  const { t } = useI18n();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const runtimeConfig = initialConfig as Partial<LoraConfig>;
  const region = normalizeRegion(runtimeConfig.region || 'AS923');
  const initialDriver: UplinkDriver = runtimeConfig.uplink_driver === 'station' ? 'station' : 'pktfwd';
  const plans = useMemo(() => plansFor(region), [region]);
  const initialForm = useMemo(() => toForm(initialConfig), [initialConfig]);
  const [snapshot, setSnapshot] = useState<RadioForm>(() => cloneForm(initialForm));
  const [form, setForm] = useState<RadioForm>(() => cloneForm(initialForm));
  const [frequencyErrors, setFrequencyErrors] = useState<Array<NumericErrorKey | null>>(() => Array(8).fill(null));
  const [fieldErrors, setFieldErrors] = useState<Partial<Record<NumericField, NumericErrorKey>>>({});
  const [frequencyError, setFrequencyError] = useState<string | null>(() => (
    validateFrequencies(parseFrequencyDrafts(initialForm.chan_freqs) ?? [], region, initialForm.chan_radios)
  ));
  const [manualEdit, setManualEdit] = useState(false);
  const [selectedByUser, setSelectedByUser] = useState(false);
  const [saving, setSaving] = useState(false);
  const [confirmationBusy, setConfirmationBusy] = useState<RestartType | null>(null);
  const [restartBusy, setRestartBusy] = useState<RestartType | null>(null);
  const saveGuard = useRef(false);
  const restartGuard = useRef(false);
  const currentFrequencies = parseFrequencyDrafts(form.chan_freqs);
  const mappingError = validateRadioMapping(form.chan_radios);
  const currentFrequencyValidation = currentFrequencies
    ? validateFrequencies(currentFrequencies, region, form.chan_radios)
    : null;
  const selectedPlan = currentFrequencies && currentFrequencyValidation === null
    ? matchPlan(plans, currentFrequencies)
    : '';
  const errorMessage = translatedFrequencyError(mappingError ?? frequencyError, t);
  const busy = saving || confirmationBusy !== null || restartBusy !== null;

  const updateFrequency = (index: number, value: string) => {
    setForm((current) => ({
      ...current,
      chan_freqs: current.chan_freqs.map((frequency, currentIndex) => currentIndex === index ? value : frequency),
    }));
    setFrequencyErrors((current) => current.map((error, currentIndex) => currentIndex === index ? null : error));
    setFrequencyError(null);
    setManualEdit(true);
    setSelectedByUser(false);
  };

  const blurFrequency = (index: number) => {
    const result = parseIntegerDraft(form.chan_freqs[index] ?? '');
    setFrequencyErrors((current) => current.map((error, currentIndex) => currentIndex === index ? result.error : error));
    const frequencies = parseFrequencyDrafts(form.chan_freqs);
    setFrequencyError(frequencies ? validateFrequencies(frequencies, region, form.chan_radios) : null);
  };

  const selectPlan = (id: string) => {
    const plan = plans.find((candidate) => candidate.id === id);
    if (!plan) return;
    const frequencies = plan.freqs.map(String);
    setForm((current) => ({ ...current, chan_freqs: frequencies }));
    setFrequencyErrors(Array(8).fill(null));
    setFrequencyError(validateFrequencies(plan.freqs, region, form.chan_radios));
    setManualEdit(false);
    setSelectedByUser(true);
  };

  const updateStandard = <K extends 'enable' | 'radio' | 'bandwidth' | 'spread_factor'>(key: K, value: LoraStandardChannel[K]) => {
    setForm((current) => ({
      ...current,
      chan_Lora_std: { ...current.chan_Lora_std, [key]: value },
    }));
  };

  const updateStandardIf = (value: string) => {
    setForm((current) => ({
      ...current,
      chan_Lora_std: { ...current.chan_Lora_std, if: value },
    }));
    setFieldErrors((current) => ({ ...current, standardIf: undefined }));
  };

  const updateBeacon = (key: BeaconField, value: string) => {
    setForm((current) => ({ ...current, [key]: value }));
    setFieldErrors((current) => ({ ...current, [key]: undefined }));
  };

  const blurNumericField = (key: NumericField, value: string) => {
    const result = parseIntegerDraft(value);
    setFieldErrors((current) => ({ ...current, [key]: result.error ?? undefined }));
  };

  const reset = () => {
    const restored = cloneForm(snapshot);
    setForm(restored);
    setFrequencyErrors(Array(8).fill(null));
    setFieldErrors({});
    setFrequencyError(validateFrequencies(
      parseFrequencyDrafts(restored.chan_freqs) ?? [],
      region,
      restored.chan_radios,
    ));
    setManualEdit(false);
    setSelectedByUser(false);
  };

  const save = async () => {
    if (saveGuard.current || restartGuard.current) return;
    saveGuard.current = true;
    const validation = validateDrafts(form, region);
    setFrequencyErrors(validation.frequencyErrors);
    setFieldErrors(validation.fieldErrors);
    setFrequencyError(validation.frequencyError);
    if (!validation.parsed) {
      saveGuard.current = false;
      return;
    }

    const parsed = validation.parsed;
    setSaving(true);
    try {
      if (initialDriver === 'station') {
        const accepted = await confirm({
          title: t('radio.saveBasicTitle'),
          message: t('radio.saveBasicMessage'),
          confirmLabel: t('radio.saveBasicAction'),
        });
        if (!accepted) return;
      }

      const body: LoraUpdate = {
        chan_freqs: [...parsed.chan_freqs],
        chan_Lora_std: {
          enable: form.chan_Lora_std.enable,
          radio: form.chan_Lora_std.radio,
          if: parsed.standardIf,
          bandwidth: form.chan_Lora_std.bandwidth,
          spread_factor: form.chan_Lora_std.spread_factor,
        },
        beacon_period: parsed.beacons.beacon_period,
        beacon_freq_hz: parsed.beacons.beacon_freq_hz,
        beacon_datarate: parsed.beacons.beacon_datarate,
        beacon_bw_hz: parsed.beacons.beacon_bw_hz,
        beacon_power: parsed.beacons.beacon_power,
        beacon_infodesc: parsed.beacons.beacon_infodesc,
        restart: true,
      };
      const result = await api.putLora(body);
      const saved = cloneForm(form);
      setSnapshot(saved);
      setForm(saved);
      setFrequencyErrors(Array(8).fill(null));
      setFieldErrors({});
      setFrequencyError(null);
      setManualEdit(false);
      setSelectedByUser(false);
      if (result.restart_scheduled === true) {
        pushToast({ kind: 'success', title: t('radio.restartScheduled'), message: t('radio.restartScheduledMessage') });
      } else if (resultIndicatesStation(result) || initialDriver === 'station') {
        pushToast({ kind: 'info', title: t('radio.savedPersisted'), message: t('radio.savedStationMessage') });
      } else {
        pushToast({ kind: 'info', title: t('radio.savedPersisted'), message: t('radio.savedNoRestartMessage') });
      }
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('radio.saveFailed'), message: <ErrorToastMessage error={error} /> });
    } finally {
      setSaving(false);
      saveGuard.current = false;
    }
  };

  const restart = async (type: RestartType) => {
    if (restartGuard.current || saveGuard.current) return;
    restartGuard.current = true;
    setConfirmationBusy(type);
    const isLora = type === 'lora';
    const isStation = isLora && initialDriver === 'station';
    try {
      const accepted = await confirm({
        title: t(isStation ? 'radio.restartStationTitle' : isLora ? 'radio.restartLoraTitle' : 'confirm.reboot.title'),
        message: t(isStation ? 'radio.restartStationMessage' : isLora ? 'radio.restartLoraMessage' : 'confirm.reboot.message'),
        confirmLabel: t(isStation ? 'radio.restartStationAction' : isLora ? 'radio.restartLoraAction' : 'confirm.reboot.action'),
        kind: 'danger',
      });
      if (!accepted) return;

      setConfirmationBusy(null);
      setRestartBusy(type);
      const result = await api.restart(type);
      if (isLora && result.restarted === false && result.restarting !== true) {
        throw new Error(t('radio.restartFailed'));
      }
      pushToast({
        kind: type === 'system' ? 'info' : 'success',
        title: t(type === 'lora' ? 'radio.restartLoraSucceeded' : 'radio.restartSystemSucceeded'),
      });
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('radio.restartFailed'), message: <ErrorToastMessage error={error} /> });
    } finally {
      setConfirmationBusy(null);
      setRestartBusy(null);
      restartGuard.current = false;
    }
  };

  const submit = (event: FormEvent<HTMLFormElement>) => {
    event.preventDefault();
    void save();
  };

  return (
    <form className="radio-editor" onSubmit={submit} noValidate>
      {initialDriver === 'station' ? (
        <div className="wc-callout warn radio-station-warning" role="note">
          <Icon name="alert" />
          <span><strong>BasicStation</strong> · {t('radio.stationWarning')} <a href="#/lns">{t('radio.stationLink')}</a></span>
        </div>
      ) : null}

      <div className="wc-oneliner"><Icon name="info" /><span>{t('radio.intro')}</span></div>

      <Card title={<span className="card-title-content"><Icon name="radio" />{t('radio.frequencyTitle')}</span>} className="radio-frequency-card">
        <div className="wc-form4 radio-plan-grid">
          <div className="field radio-readonly-field" role="group" aria-labelledby="radio-region-label">
            <span id="radio-region-label">{t('radio.region')}</span>
            <div className="radio-readonly-value"><StatusPill kind="info"><Icon name="lock" />{region}</StatusPill></div>
            <span className="field-hint">{t('radio.regionHint')}</span>
          </div>

          {plans.length > 0 ? (
            <Field
              id="radio-plan"
              label={t('radio.plan')}
              className="span2"
              hint={selectedPlan
                ? selectedByUser ? t('radio.planFilled') : t('radio.planMatched')
                : manualEdit ? t('radio.planManual') : t('radio.planSelectHint')}
            >
              <select className="wc-input" value={selectedPlan} disabled={busy} onChange={(event) => selectPlan(event.currentTarget.value)}>
                <option value="">{manualEdit || !selectedPlan ? t('radio.customPlan') : t('radio.selectPlan')}</option>
                {plans.map((plan) => <option key={plan.id} value={plan.id}>{planLabel(plan, region, t)}</option>)}
              </select>
            </Field>
          ) : (
            <div className="field span2 radio-plan-empty" role="status">
              <span>{t('radio.plan')}</span>
              <p>{t('radio.planUnavailable')} <strong>{region}</strong></p>
            </div>
          )}

          <div className="field radio-readonly-field" role="group" aria-labelledby="radio-channel-count-label">
            <span id="radio-channel-count-label">{t('radio.channelCount')}</span>
            <div className="radio-channel-count"><strong>8</strong><span>{t('radio.hardwareLimit')}</span></div>
          </div>
        </div>

        {EXTENDED_PLAN[region] ? (
          <div className="wc-callout radio-extended-note" role="note">
            <Icon name="info" />
            <span><strong>{region} · {t('radio.extendedTitle')}</strong> {t('radio.extendedMessage')}</span>
          </div>
        ) : null}

        <div className="wc-hline" />
        <fieldset className="radio-channel-fieldset">
          <legend>{t('radio.channels')}</legend>
          <div className="gd-chan">
            {form.chan_freqs.map((frequency, index) => {
              const radio = form.chan_radios[index];
              const radioLabel = radio === 0 || radio === 1 ? String(radio) : '?';
              const id = `radio-frequency-${index}`;
              const mhzId = `${id}-mhz`;
              const draftError = frequencyErrors[index] ?? null;
              const parsedFrequency = parseIntegerDraft(frequency);
              const globalInvalid = frequencyError === 'radio.validation.eightRequired'
                || frequencyError === 'radio.validation.finite'
                || frequencyError === 'radio.validation.safeInteger'
                || frequencyError === 'radio.validation.ascending'
                || frequencyError === 'radio.validation.regionBand'
                || frequencyError === 'radio.validation.hardwareBand'
                || (radio === 0 && frequencyError === 'radio.validation.radio0Span')
                || (radio === 1 && frequencyError === 'radio.validation.radio1Span');
              const invalid = Boolean(draftError) || globalInvalid;
              const describedBy = [
                mhzId,
                draftError ? `${id}-error` : null,
                globalInvalid ? 'radio-frequency-error' : null,
              ].filter(Boolean).join(' ');
              return (
                <div className="radio-channel" data-radio={radio === 0 || radio === 1 ? radio : undefined} key={id}>
                  <label htmlFor={id}>CH{index + 1} · radio_{radioLabel}</label>
                  <input
                    id={id}
                    className="wc-input mono"
                    type="text"
                    inputMode="numeric"
                    pattern="[0-9]*"
                    value={frequency}
                    disabled={busy}
                    aria-invalid={invalid || undefined}
                    aria-describedby={describedBy}
                    onChange={(event) => updateFrequency(index, event.currentTarget.value)}
                    onBlur={() => blurFrequency(index)}
                  />
                  <span id={mhzId} className="radio-mhz">
                    {parsedFrequency.value !== null && parsedFrequency.value > 0
                      ? `${(parsedFrequency.value / 1_000_000).toFixed(3)} MHz`
                      : '—'}
                  </span>
                  {draftError ? <span className="field-error radio-channel-error" id={`${id}-error`} role="alert">{translatedNumericError(draftError, t)}</span> : null}
                </div>
              );
            })}
          </div>
          <p className="field-hint radio-chain-hint"><span className="radio-key radio-key-one" />{t('radio.radioChainsHint')} {t('radio.channelsHint')}</p>
          {errorMessage ? <p className="field-error radio-frequency-error" id="radio-frequency-error" role="alert" aria-live="assertive"><Icon name="alert" />{errorMessage}</p> : null}
        </fieldset>
      </Card>

      <Card
        title={<span className="card-title-content"><Icon name="radio" />{t('radio.standardTitle')}</span>}
        actions={<Switch checked={form.chan_Lora_std.enable} disabled={busy} onChange={(checked) => updateStandard('enable', checked)} label={t('radio.standardEnabled')} />}
      >
        <div className="wc-form4">
          <Field id="radio-standard-chain" label={t('radio.standardRadio')}>
            <select className="wc-input" value={form.chan_Lora_std.radio} disabled={busy} onChange={(event) => updateStandard('radio', trustedOption(event.currentTarget.value, [0, 1], 1))}>
              <option value={0}>radio_0</option>
              <option value={1}>radio_1</option>
            </select>
          </Field>
          <Field id="radio-standard-if" label={t('radio.standardIf')} error={translatedNumericError(fieldErrors.standardIf, t)}>
            <input className="wc-input mono" type="text" inputMode="numeric" pattern="-?[0-9]*" value={form.chan_Lora_std.if} disabled={busy} onChange={(event) => updateStandardIf(event.currentTarget.value)} onBlur={() => blurNumericField('standardIf', form.chan_Lora_std.if)} />
          </Field>
          <Field id="radio-standard-bandwidth" label={t('radio.standardBandwidth')}>
            <select className="wc-input" value={form.chan_Lora_std.bandwidth} disabled={busy} onChange={(event) => updateStandard('bandwidth', trustedOption(event.currentTarget.value, [125_000, 250_000, 500_000], 250_000))}>
              <option value={125_000}>125 kHz</option>
              <option value={250_000}>250 kHz</option>
              <option value={500_000}>500 kHz</option>
            </select>
          </Field>
          <Field id="radio-standard-sf" label={t('radio.standardSf')}>
            <select className="wc-input" value={form.chan_Lora_std.spread_factor} disabled={busy} onChange={(event) => updateStandard('spread_factor', trustedOption(event.currentTarget.value, [7, 8, 9, 10, 11, 12], 7))}>
              {[7, 8, 9, 10, 11, 12].map((factor) => <option value={factor} key={factor}>SF{factor}</option>)}
            </select>
          </Field>
        </div>
      </Card>

      <Card title={<span className="card-title-content"><Icon name="pulse" />{t('radio.beaconTitle')}</span>}>
        <div className="wc-form4">
          <Field id="radio-beacon-period" label={t('radio.beaconPeriod')} hint={t('radio.beaconPeriodHint')} error={translatedNumericError(fieldErrors.beacon_period, t)}>
            <input className="wc-input mono" type="text" inputMode="numeric" pattern="-?[0-9]*" value={form.beacon_period} disabled={busy} onChange={(event) => updateBeacon('beacon_period', event.currentTarget.value)} onBlur={() => blurNumericField('beacon_period', form.beacon_period)} />
          </Field>
          <Field id="radio-beacon-frequency" label={t('radio.beaconFrequency')} error={translatedNumericError(fieldErrors.beacon_freq_hz, t)}>
            <input className="wc-input mono" type="text" inputMode="numeric" pattern="-?[0-9]*" value={form.beacon_freq_hz} disabled={busy} onChange={(event) => updateBeacon('beacon_freq_hz', event.currentTarget.value)} onBlur={() => blurNumericField('beacon_freq_hz', form.beacon_freq_hz)} />
          </Field>
          <Field id="radio-beacon-datarate" label={t('radio.beaconDatarate')} error={translatedNumericError(fieldErrors.beacon_datarate, t)}>
            <input className="wc-input mono" type="text" inputMode="numeric" pattern="-?[0-9]*" value={form.beacon_datarate} disabled={busy} onChange={(event) => updateBeacon('beacon_datarate', event.currentTarget.value)} onBlur={() => blurNumericField('beacon_datarate', form.beacon_datarate)} />
          </Field>
          <Field id="radio-beacon-bandwidth" label={t('radio.beaconBandwidth')} error={translatedNumericError(fieldErrors.beacon_bw_hz, t)}>
            <input className="wc-input mono" type="text" inputMode="numeric" pattern="-?[0-9]*" value={form.beacon_bw_hz} disabled={busy} onChange={(event) => updateBeacon('beacon_bw_hz', event.currentTarget.value)} onBlur={() => blurNumericField('beacon_bw_hz', form.beacon_bw_hz)} />
          </Field>
          <Field id="radio-beacon-power" label={t('radio.beaconPower')} error={translatedNumericError(fieldErrors.beacon_power, t)}>
            <input className="wc-input mono" type="text" inputMode="numeric" pattern="-?[0-9]*" value={form.beacon_power} disabled={busy} onChange={(event) => updateBeacon('beacon_power', event.currentTarget.value)} onBlur={() => blurNumericField('beacon_power', form.beacon_power)} />
          </Field>
          <Field id="radio-beacon-info" label={t('radio.beaconInfo')} error={translatedNumericError(fieldErrors.beacon_infodesc, t)}>
            <input className="wc-input mono" type="text" inputMode="numeric" pattern="-?[0-9]*" value={form.beacon_infodesc} disabled={busy} onChange={(event) => updateBeacon('beacon_infodesc', event.currentTarget.value)} onBlur={() => blurNumericField('beacon_infodesc', form.beacon_infodesc)} />
          </Field>
        </div>
      </Card>

      <div className="wc-formbar radio-action-bar">
        <button className="wc-btn primary" type="submit" disabled={busy}><Icon name="radio" />{saving ? t('common.state.saving') : t('radio.saveApply')}</button>
        <button className="wc-btn ghost" type="button" disabled={busy} onClick={reset}>{t('common.actions.reset')}</button>
        <span className="field-hint radio-save-hint">{t('radio.saveHint')}</span>
        <button className="wc-btn ghost" type="button" disabled={busy} onClick={() => void restart('lora')}><Icon name="reboot" />{restartBusy === 'lora' ? t('radio.restarting') : t('radio.restartLora')}</button>
        <button className="wc-btn danger" type="button" disabled={busy} onClick={() => void restart('system')}><Icon name="reboot" />{restartBusy === 'system' ? t('radio.restarting') : t('radio.restartSystem')}</button>
      </div>
    </form>
  );
}

export function RadioPage() {
  const api = useApi();
  const { t } = useI18n();
  const resource = useAsyncResource((signal) => api.getLora(signal), {
    timeoutMs: 10_000,
    isEmpty: (config) => !config,
  });

  return (
    <div className="network-config-page radio-page">
      <h1 className="page-heading">{t('radio.pageTitle')}</h1>
      <AsyncState state={resource}>{(config) => <RadioConfiguration initialConfig={config} />}</AsyncState>
    </div>
  );
}
