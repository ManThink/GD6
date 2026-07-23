import { Component, Fragment, type ErrorInfo, type ReactNode } from 'react';
import { useI18n } from '../i18n/I18nProvider';

interface BoundaryCopy {
  title: string;
  message: string;
  retry: string;
}

interface BoundaryProps {
  children: ReactNode;
  copy: BoundaryCopy;
  onError?: (error: Error, info: ErrorInfo) => void;
  onRetry?: () => void;
}

interface BoundaryState {
  error: Error | null;
  retryKey: number;
}

class PageErrorBoundaryImpl extends Component<BoundaryProps, BoundaryState> {
  state: BoundaryState = { error: null, retryKey: 0 };

  static getDerivedStateFromError(error: Error): Partial<BoundaryState> {
    return { error };
  }

  componentDidCatch(error: Error, info: ErrorInfo) {
    this.props.onError?.(error, info);
  }

  retry = () => {
    this.props.onRetry?.();
    this.setState(({ retryKey }) => ({ error: null, retryKey: retryKey + 1 }));
  };

  render() {
    if (this.state.error) {
      return (
        <section className="page-error" role="alert">
          <h2>{this.props.copy.title}</h2>
          <p>{this.props.copy.message}</p>
          <button type="button" onClick={this.retry}>
            {this.props.copy.retry}
          </button>
        </section>
      );
    }
    return <Fragment key={this.state.retryKey}>{this.props.children}</Fragment>;
  }
}

export interface PageErrorBoundaryProps {
  children: ReactNode;
  onError?: (error: Error, info: ErrorInfo) => void;
  onRetry?: () => void;
}

export function PageErrorBoundary({ children, onError, onRetry }: PageErrorBoundaryProps) {
  const { t } = useI18n();
  return (
    <PageErrorBoundaryImpl
      copy={{
        title: t('async.pageError.title'),
        message: t('async.pageError.message'),
        retry: t('common.actions.retry'),
      }}
      onError={onError}
      onRetry={onRetry}
    >
      {children}
    </PageErrorBoundaryImpl>
  );
}
