import { render, type RenderOptions, type RenderResult } from '@testing-library/react';
import type { ReactElement, ReactNode } from 'react';
import { DialogProvider } from '../components/Dialog';
import { ToastProvider } from '../components/Toast';
import { I18nProvider } from '../i18n/I18nProvider';
import type { Language } from '../i18n/catalog';

export interface ProviderRenderOptions extends Omit<RenderOptions, 'wrapper'> {
  language?: Language;
}

export function renderWithProviders(
  ui: ReactElement,
  { language = 'zh', ...options }: ProviderRenderOptions = {},
): RenderResult {
  function Wrapper({ children }: { children: ReactNode }) {
    return (
      <I18nProvider initialLanguage={language}>
        <ToastProvider>
          <DialogProvider>{children}</DialogProvider>
        </ToastProvider>
      </I18nProvider>
    );
  }

  return render(ui, { wrapper: Wrapper, ...options });
}
