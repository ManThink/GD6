import { useRef, useState, type FormEvent } from 'react';

import { useApi } from '../../api/context';
import { AsyncState } from '../../components/AsyncState';
import { Card, Field, InfoGrid, InfoItem, StatusPill } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import { useI18n } from '../../i18n/I18nProvider';
import { passwordStrength, validatePasswordChange, type PasswordErrors, type PasswordValidationError } from './password';

function errorText(error: unknown): string {
  return error instanceof Error && error.message ? error.message : String(error);
}

export function UsersPage() {
  const api = useApi();
  const { t } = useI18n();
  const { pushToast } = useToast();
  const resource = useAsyncResource((signal) => api.authState().then((state) => {
    if (signal.aborted) throw new DOMException('Aborted', 'AbortError');
    return state;
  }), { timeoutMs: 10_000 });
  const [current, setCurrent] = useState('');
  const [next, setNext] = useState('');
  const [confirm, setConfirm] = useState('');
  const [errors, setErrors] = useState<PasswordErrors>({});
  const [saving, setSaving] = useState(false);
  const [usingDefault, setUsingDefault] = useState<boolean | null>(null);
  const lock = useRef(false);
  const strength = passwordStrength(next);

  const message = (error: PasswordValidationError) => t(`users.validation.${error}`);
  const submit = async (event: FormEvent) => {
    event.preventDefault();
    if (lock.current) return;
    const nextErrors = validatePasswordChange(current, next, confirm);
    setErrors(nextErrors);
    if (Object.keys(nextErrors).length) return;
    lock.current = true;
    setSaving(true);
    try {
      await api.setPassword(current, next);
      setCurrent('');
      setNext('');
      setConfirm('');
      setErrors({});
      setUsingDefault(false);
      pushToast({ kind: 'success', title: t('users.saved'), message: t('users.savedHint') });
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('users.saveFailed'), message: errorText(error) });
    } finally {
      lock.current = false;
      setSaving(false);
    }
  };

  return (
    <div className="users-page">
      <h1 className="page-heading">{t('users.pageTitle')}</h1>
      <AsyncState state={resource}>{(auth) => {
        const isUsingDefault = usingDefault ?? auth.using_default;
        return <>
          <div className="wc-oneliner"><Icon name="info" /><span>{t('users.intro')}</span></div>
          {isUsingDefault ? <div className="wc-callout warn" role="alert"><Icon name="alert" /><span><strong>{t('users.defaultWarningTitle')}</strong> {t('users.defaultWarning')}</span></div> : null}
          <div className="gd-split users-layout">
            <form onSubmit={(event) => void submit(event)}>
              <Card title={<span className="card-title-content"><Icon name="lock" />{t('users.changeTitle')}</span>}>
                <div className="wc-form4 users-password-grid">
                  <Field id="users-current" className="span2" label={t('users.current')} required error={errors.current ? message(errors.current) : undefined}><input className="wc-input" type="password" autoComplete="current-password" value={current} disabled={saving} onChange={(event) => { setCurrent(event.currentTarget.value); setErrors((value) => ({ ...value, current: undefined })); }} /></Field>
                  <div className="span2" />
                  <Field id="users-next" className="span2" label={t('users.next')} required error={errors.next ? message(errors.next) : undefined} hint={next ? <span>{t('users.strength')}: <strong>{t(`users.strength.${strength.level}`)}</strong></span> : t('users.passwordHint')}><input className="wc-input" type="password" autoComplete="new-password" value={next} disabled={saving} onChange={(event) => { setNext(event.currentTarget.value); setErrors((value) => ({ ...value, next: undefined })); }} /></Field>
                  <Field id="users-confirm" className="span2" label={t('users.confirm')} required error={errors.confirm ? message(errors.confirm) : undefined}><input className="wc-input" type="password" autoComplete="new-password" value={confirm} disabled={saving} onChange={(event) => { setConfirm(event.currentTarget.value); setErrors((value) => ({ ...value, confirm: undefined })); }} /></Field>
                </div>
                <div className="wc-callout info users-session-note"><Icon name="info" /><span>{t('users.sessionHint')}</span></div>
                <div className="wc-formbar users-actions"><button className="wc-btn primary" type="submit" disabled={saving}>{saving ? t('common.state.saving') : t('users.submit')}</button></div>
              </Card>
            </form>
            <aside className="gd-side"><Card title={t('users.authTitle')}><InfoGrid><InfoItem label={t('users.authMethod')} value={t('users.authMethodValue')} /><InfoItem label={t('users.tokenLifetime')} value="24 h" /><InfoItem label={t('users.minimumLength')} value="8" /><InfoItem label={t('users.currentState')} value={<StatusPill kind={isUsingDefault ? 'warning' : 'success'}>{t(isUsingDefault ? 'users.defaultState' : 'users.customState')}</StatusPill>} /></InfoGrid></Card></aside>
          </div>
        </>;
      }}</AsyncState>
    </div>
  );
}
