import { cleanup, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { I18nProvider, useI18n } from './I18nProvider';
import { LANGUAGES, catalogs } from './catalog';

const originalDocumentLanguage = document.documentElement.getAttribute('lang');
const languageTags = { zh: 'zh-CN', en: 'en', ja: 'ja', es: 'es' } as const;

afterEach(() => {
  cleanup();
  window.localStorage.clear();
  if (originalDocumentLanguage === null) document.documentElement.removeAttribute('lang');
  else document.documentElement.setAttribute('lang', originalDocumentLanguage);
});

function LanguageProbe() {
  const { language, setLanguage, t } = useI18n();
  return (
    <div>
      <output>{t('common.actions.save')}</output>
      <span>{language}</span>
      {LANGUAGES.map((next) => (
        <button key={next} type="button" onClick={() => setLanguage(next)}>
          {next}
        </button>
      ))}
    </div>
  );
}

describe('I18nProvider', () => {
  it('switches all four complete typed catalogs without reloading or observing the DOM', async () => {
    const user = userEvent.setup();
    const locationBefore = window.location.href;
    const observer = vi.spyOn(window, 'MutationObserver');
    document.documentElement.lang = 'x-test';
    const view = render(
      <I18nProvider initialLanguage="zh">
        <LanguageProbe />
      </I18nProvider>,
    );

    for (const language of LANGUAGES) {
      await user.click(screen.getByRole('button', { name: language }));
      expect(screen.getByText(catalogs[language]['common.actions.save'])).toBeInTheDocument();
      expect(window.localStorage.getItem('gd6.language')).toBe(language);
      expect(document.documentElement.lang).toBe(languageTags[language]);
    }

    expect(window.location.href).toBe(locationBefore);
    expect(observer).not.toHaveBeenCalled();
    view.unmount();
    expect(document.documentElement.lang).toBe('x-test');
  });

  it('falls back to Chinese for an invalid persisted language', () => {
    window.localStorage.setItem('gd6.language', 'invalid');
    render(
      <I18nProvider>
        <LanguageProbe />
      </I18nProvider>,
    );

    expect(screen.getByText('zh', { selector: 'span' })).toBeInTheDocument();
    expect(screen.getByText(catalogs.zh['common.actions.save'])).toBeInTheDocument();
  });
});
