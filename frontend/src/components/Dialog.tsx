import {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useRef,
  useState,
  type KeyboardEvent as ReactKeyboardEvent,
  type ReactNode,
} from 'react';
import { useI18n } from '../i18n/I18nProvider';

export interface ConfirmOptions {
  title: ReactNode;
  message: ReactNode;
  confirmLabel?: ReactNode;
  cancelLabel?: ReactNode;
  kind?: 'default' | 'danger';
  action?: () => void | Promise<void>;
}

export type Confirm = (options: ConfirmOptions) => Promise<boolean>;

interface DialogRequest {
  id: number;
  options: ConfirmOptions;
  resolve: (result: boolean) => void;
  restoreFocusTo: HTMLElement | null;
}

const ConfirmContext = createContext<Confirm | null>(null);

const FOCUSABLE = [
  'button:not([disabled])',
  '[href]',
  'input:not([disabled])',
  'select:not([disabled])',
  'textarea:not([disabled])',
  '[tabindex]:not([tabindex="-1"])',
].join(',');

function focusableElements(container: HTMLElement): HTMLElement[] {
  return Array.from(container.querySelectorAll<HTMLElement>(FOCUSABLE)).filter(
    (element) => !element.hasAttribute('hidden') && element.getAttribute('aria-hidden') !== 'true',
  );
}

export interface DialogProviderProps {
  children: ReactNode;
}

export function DialogProvider({ children }: DialogProviderProps) {
  const { t } = useI18n();
  const sequence = useRef(0);
  const mounted = useRef(false);
  const activeRequest = useRef<DialogRequest | null>(null);
  const dialogRef = useRef<HTMLDivElement | null>(null);
  const [request, setRequest] = useState<DialogRequest | null>(null);
  const [busy, setBusy] = useState(false);
  const [actionError, setActionError] = useState<string | null>(null);

  const isActive = useCallback(
    (requestId: number) => mounted.current && activeRequest.current?.id === requestId,
    [],
  );

  const settle = useCallback((requestId: number, result: boolean) => {
    const current = activeRequest.current;
    if (!mounted.current || current?.id !== requestId) return;
    activeRequest.current = null;
    current.resolve(result);
    setRequest(null);
    setBusy(false);
    setActionError(null);
  }, []);

  const confirm = useCallback<Confirm>((options) => {
    const previous = activeRequest.current;
    const activeElement = document.activeElement;
    let restoreFocusTo = activeElement instanceof HTMLElement ? activeElement : null;
    if (previous && dialogRef.current?.contains(activeElement)) {
      restoreFocusTo = previous.restoreFocusTo;
    }
    activeRequest.current = null;
    previous?.resolve(false);
    setBusy(false);
    setActionError(null);
    return new Promise<boolean>((resolve) => {
      const next = { id: ++sequence.current, options, resolve, restoreFocusTo };
      activeRequest.current = next;
      setRequest(next);
    });
  }, []);

  useEffect(() => {
    mounted.current = true;
    return () => {
      mounted.current = false;
      const current = activeRequest.current;
      activeRequest.current = null;
      current?.resolve(false);
    };
  }, []);

  useEffect(() => {
    if (!request) return;
    const dialog = dialogRef.current;
    (dialog ? focusableElements(dialog)[0] ?? dialog : null)?.focus();
    return () => {
      if (request.restoreFocusTo?.isConnected) request.restoreFocusTo.focus();
    };
  }, [request]);

  useEffect(() => {
    if (!request) return;
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') {
        if (!busy) {
          event.preventDefault();
          settle(request.id, false);
        }
        return;
      }
      if (event.key !== 'Tab' || !dialogRef.current) return;
      const focusable = focusableElements(dialogRef.current);
      if (focusable.length === 0) {
        event.preventDefault();
        dialogRef.current.focus();
        return;
      }
      const first = focusable[0];
      const last = focusable[focusable.length - 1];
      if (event.shiftKey && document.activeElement === first) {
        event.preventDefault();
        last?.focus();
      } else if (!event.shiftKey && document.activeElement === last) {
        event.preventDefault();
        first?.focus();
      }
    };
    document.addEventListener('keydown', onKeyDown);
    return () => document.removeEventListener('keydown', onKeyDown);
  }, [busy, request, settle]);

  const accept = async () => {
    if (!request || busy) return;
    const acceptedRequest = request;
    if (!acceptedRequest.options.action) {
      settle(acceptedRequest.id, true);
      return;
    }
    setBusy(true);
    setActionError(null);
    try {
      await acceptedRequest.options.action();
      if (!isActive(acceptedRequest.id)) return;
      settle(acceptedRequest.id, true);
    } catch (error: unknown) {
      if (!isActive(acceptedRequest.id)) return;
      setActionError(error instanceof Error ? error.message : String(error));
      setBusy(false);
    }
  };

  const stopPropagation = (event: ReactKeyboardEvent) => {
    if (event.key === 'Escape' && busy) event.stopPropagation();
  };

  return (
    <ConfirmContext.Provider value={confirm}>
      {children}
      {request ? (
        <div className="dialog-backdrop" aria-hidden="false">
          <div
            ref={dialogRef}
            className={`dialog dialog-${request.options.kind ?? 'default'}`}
            role="dialog"
            aria-modal="true"
            aria-labelledby={`dialog-${request.id}-title`}
            aria-describedby={`dialog-${request.id}-message`}
            tabIndex={-1}
            onKeyDown={stopPropagation}
          >
            <h2 id={`dialog-${request.id}-title`}>{request.options.title}</h2>
            <div id={`dialog-${request.id}-message`}>{request.options.message}</div>
            {actionError ? <p role="alert">{actionError}</p> : null}
            <div className="dialog-actions">
              <button type="button" disabled={busy} onClick={() => settle(request.id, false)}>
                {request.options.cancelLabel ?? t('common.actions.cancel')}
              </button>
              <button type="button" disabled={busy} onClick={() => void accept()}>
                {request.options.confirmLabel ?? t('common.actions.confirm')}
              </button>
            </div>
          </div>
        </div>
      ) : null}
    </ConfirmContext.Provider>
  );
}

export function useConfirm(): Confirm {
  const confirm = useContext(ConfirmContext);
  if (!confirm) throw new Error('useConfirm must be used within DialogProvider');
  return confirm;
}
