import { useEffect, useRef, useState, type FormEvent } from 'react';

import { useAuth } from '../../app/AuthProvider';
import { Field } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useI18n } from '../../i18n/I18nProvider';
import { LANGUAGES, type Language } from '../../i18n/catalog';
import thinklinkLogo from '../../assets/tkl-logo-white.png';

export function LoginPage() {
  const { login } = useAuth();
  const { language, setLanguage, t } = useI18n();
  const passwordRef = useRef<HTMLInputElement | null>(null);
  const [password, setPassword] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [errorDetail, setErrorDetail] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const [logoFailed, setLogoFailed] = useState(false);

  useEffect(() => passwordRef.current?.focus(), []);

  const submit = async (event: FormEvent<HTMLFormElement>) => {
    event.preventDefault();
    if (!password) {
      setError(t('validation.required'));
      setErrorDetail(null);
      passwordRef.current?.focus();
      return;
    }

    setBusy(true);
    setError(null);
    setErrorDetail(null);
    try {
      await login(password);
    } catch (reason) {
      setBusy(false);
      const invalidPassword = reason instanceof Error && reason.message === 'invalid password';
      setError(invalidPassword ? t('login.failed') : t('login.requestFailed'));
      setErrorDetail(!invalidPassword && reason instanceof Error ? reason.message : null);
      passwordRef.current?.select();
    }
  };

  return (
    <main className="gd-login">
      <section className="gd-login-promo" aria-labelledby="login-promo-title">
        <div id="login-promo-title" className="thinklink-brand">
          {logoFailed
            ? <span className="thinklink-fallback">ThinkLink</span>
            : <img className="thinklink-logo" src={thinklinkLogo} alt="ThinkLink" onError={() => setLogoFailed(true)} />}
        </div>
        <p className="tagline">{t('login.heroSubtitle')}</p>
        <div className="caps">
          <div className="cap"><span className="cap-icon"><Icon name="server" /></span><span><b>{t('login.capabilityAccess')}</b><br />{t('login.capabilityAccessDetail')}</span></div>
          <div className="cap"><span className="cap-icon"><Icon name="pulse" /></span><span><b>{t('login.capabilityRules')}</b><br />{t('login.capabilityRulesDetail')}</span></div>
          <div className="cap"><span className="cap-icon"><Icon name="shield" /></span><span><b>{t('login.capabilitySecurity')}</b><br />{t('login.capabilitySecurityDetail')}</span></div>
        </div>
        <nav className="login-brand-links" aria-label="ThinkLink">
          <a className="login-brand-link" href="https://think-link.net" target="_blank" rel="noreferrer">
            <strong>{t('login.website')}</strong>
            <small>think-link.net</small>
            <span aria-hidden="true">↗</span>
          </a>
          <a className="login-brand-link" href="https://thinklink.manthink.cn" target="_blank" rel="noreferrer">
            <strong>{t('login.cloud')}</strong>
            <small>thinklink.manthink.cn</small>
            <span aria-hidden="true">↗</span>
          </a>
        </nav>
      </section>

      <section className="gd-login-form" aria-labelledby="login-title">
        <div className="login-form-content">
          <h2 id="login-title" className="login-tool-title">gwTool</h2>
          <p className="lead">{t('login.subtitle')}</p>
          <form autoComplete="on" onSubmit={(event) => void submit(event)}>
            <Field id="login-password" label={t('login.passwordLabel')} error={error} required>
              <input
                ref={passwordRef}
                className="wc-input"
                type="password"
                autoComplete="current-password"
                placeholder={t('login.passwordPlaceholder')}
                value={password}
                disabled={busy}
                onChange={(event) => setPassword(event.currentTarget.value)}
              />
            </Field>
            {errorDetail ? <details className="technical-details login-error-details"><summary>{t('async.technicalDetails')}</summary><code>{errorDetail}</code></details> : null}
            <button className="wc-btn primary login-submit" type="submit" disabled={busy}>
              {busy ? t('login.submitting') : t('login.submit')}
            </button>
          </form>

          <div className="login-language">
            <label htmlFor="login-language">{t('shell.language')}</label>
            <select id="login-language" className="wc-select gd-langsel" value={language} onChange={(event) => setLanguage(event.currentTarget.value as Language)}>
              {LANGUAGES.map((item) => <option key={item} value={item}>{t(`language.${item}`)}</option>)}
            </select>
          </div>

          <div className="wc-callout info login-reset"><span><b>{t('login.resetTitle')}</b> {t('login.resetMessage')}</span></div>
          <p className="login-foot">{t('login.footer')}</p>
        </div>
      </section>
    </main>
  );
}
