import type { ReactNode } from 'react';
import type { AsyncResourceState } from '../hooks/useAsyncResource';
import { useI18n } from '../i18n/I18nProvider';

export interface AsyncStateProps<T> {
  state: AsyncResourceState<T>;
  children: (data: T) => ReactNode;
  className?: string;
  loading?: ReactNode;
  empty?: ReactNode;
}

function errorMessage(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

export function AsyncState<T>({
  state,
  children,
  className = 'async-state',
  loading,
  empty,
}: AsyncStateProps<T>) {
  const { t } = useI18n();

  if (state.status === 'success') return <>{children(state.data)}</>;
  if (state.status === 'loading') {
    return (
      <div className={className} role="status" aria-live="polite">
        {loading ?? <p>{t('async.loading')}</p>}
      </div>
    );
  }
  if (state.status === 'empty') {
    return (
      <div className={className} role="status">
        {empty ?? (
          <>
            <h3>{t('async.empty.title')}</h3>
            <p>{t('async.empty.message')}</p>
          </>
        )}
      </div>
    );
  }

  const isTimeout = state.status === 'timeout';
  const detail = state.status === 'error' ? errorMessage(state.error) : null;
  return (
    <div className={className} role="alert">
      <h3>{t(isTimeout ? 'async.timeout.title' : 'async.error.title')}</h3>
      <p>{detail ?? t(isTimeout ? 'async.timeout.message' : 'async.error.message')}</p>
      <button type="button" onClick={state.retry}>
        {t('common.actions.retry')}
      </button>
    </div>
  );
}
