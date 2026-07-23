import {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useRef,
  useState,
  type ReactNode,
} from 'react';
import { useI18n } from '../i18n/I18nProvider';

export type ToastKind = 'success' | 'error' | 'info' | 'warning';

export interface ToastInput {
  kind: ToastKind;
  title: ReactNode;
  message?: ReactNode;
}

interface ToastItem extends ToastInput {
  id: number;
}

export interface ToastContextValue {
  pushToast: (toast: ToastInput) => number;
  dismissToast: (id: number) => void;
}

const ToastContext = createContext<ToastContextValue | null>(null);

export interface ToastProviderProps {
  children: ReactNode;
  durationMs?: number;
}

export function ToastProvider({ children, durationMs = 4_200 }: ToastProviderProps) {
  const { t } = useI18n();
  const sequence = useRef(0);
  const timers = useRef(new Map<number, number>());
  const [items, setItems] = useState<ToastItem[]>([]);

  const dismissToast = useCallback((id: number) => {
    const timer = timers.current.get(id);
    if (timer !== undefined) window.clearTimeout(timer);
    timers.current.delete(id);
    setItems((current) => current.filter((item) => item.id !== id));
  }, []);

  const pushToast = useCallback(
    (toast: ToastInput) => {
      const id = ++sequence.current;
      setItems((current) => [...current, { ...toast, id }]);
      const timer = window.setTimeout(() => dismissToast(id), durationMs);
      timers.current.set(id, timer);
      return id;
    },
    [dismissToast, durationMs],
  );

  useEffect(() => {
    const activeTimers = timers.current;
    return () => {
      for (const timer of activeTimers.values()) window.clearTimeout(timer);
      activeTimers.clear();
    };
  }, []);

  const value = useMemo(() => ({ pushToast, dismissToast }), [dismissToast, pushToast]);

  return (
    <ToastContext.Provider value={value}>
      {children}
      <div className="toast-stack" aria-live="polite" aria-relevant="additions removals">
        {items.map((item) => (
          <div
            key={item.id}
            className={`toast toast-${item.kind}`}
            role={item.kind === 'error' ? 'alert' : 'status'}
          >
            <div className="toast-body">
              <strong>{item.title}</strong>
              {item.message ? <p>{item.message}</p> : null}
            </div>
            <button
              type="button"
              aria-label={t('common.actions.dismiss')}
              onClick={() => dismissToast(item.id)}
            >
              <span aria-hidden="true">×</span>
            </button>
          </div>
        ))}
      </div>
    </ToastContext.Provider>
  );
}

export function useToast(): ToastContextValue {
  const value = useContext(ToastContext);
  if (!value) throw new Error('useToast must be used within ToastProvider');
  return value;
}
