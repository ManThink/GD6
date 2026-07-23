import type { ReactNode } from 'react';

import { useGatewayStatus } from '../../app/StatusProvider';
import { useI18n } from '../../i18n/I18nProvider';

function technicalDetail(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

export interface SharedGatewayStatusProps<T> {
  value: T | null | undefined;
  children: (value: T) => ReactNode;
}

export function SharedGatewayStatus<T>({ value, children }: SharedGatewayStatusProps<T>) {
  const gatewayStatus = useGatewayStatus();
  const { t } = useI18n();

  if (gatewayStatus.loading) {
    return <div className="async-state compact shared-gateway-status" role="status">{t('async.loading')}</div>;
  }

  if (gatewayStatus.error) {
    const detail = technicalDetail(gatewayStatus.error);
    return (
      <>
        <div className="async-state compact shared-gateway-status" role="alert">
          <h3>{t('async.error.title')}</h3>
          <p>{t('async.error.message')}</p>
          {detail ? <details className="technical-details" open><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}
          <button type="button" className="wc-btn ghost sm" onClick={gatewayStatus.refresh}>{t('common.actions.retry')}</button>
        </div>
        {value == null ? null : children(value)}
      </>
    );
  }

  if (!gatewayStatus.status || value == null) {
    return <div className="async-state compact shared-gateway-status" role="status">{t('common.unknown')}</div>;
  }

  return <>{children(value)}</>;
}
