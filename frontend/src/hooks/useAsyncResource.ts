import { useCallback, useEffect, useRef, useState } from 'react';

export type AsyncResourceState<T> =
  | { status: 'loading'; retry: () => void }
  | { status: 'success'; data: T; retry: () => void }
  | { status: 'empty'; retry: () => void }
  | { status: 'error'; error: unknown; retry: () => void }
  | { status: 'timeout'; retry: () => void };

export interface AsyncResourceOptions<T> {
  enabled?: boolean;
  isEmpty?: (data: T) => boolean;
  timeoutMs?: number;
}

export function useAsyncResource<T>(
  load: (signal: AbortSignal) => Promise<T>,
  { enabled = true, isEmpty, timeoutMs }: AsyncResourceOptions<T> = {},
): AsyncResourceState<T> {
  const loadRef = useRef(load);
  const isEmptyRef = useRef(isEmpty);
  const requestIdRef = useRef(0);
  const [attempt, setAttempt] = useState(0);
  const retry = useCallback(() => setAttempt((value) => value + 1), []);
  const [state, setState] = useState<AsyncResourceState<T>>({ status: 'loading', retry });

  loadRef.current = load;
  isEmptyRef.current = isEmpty;

  useEffect(() => {
    if (!enabled) return;

    const requestId = ++requestIdRef.current;
    const controller = new AbortController();
    let active = true;
    let timedOut = false;
    setState({ status: 'loading', retry });

    const timeout = timeoutMs === undefined
      ? undefined
      : window.setTimeout(() => {
          timedOut = true;
          controller.abort();
          if (active && requestId === requestIdRef.current) {
            setState({ status: 'timeout', retry });
          }
        }, Math.max(0, timeoutMs));

    void loadRef.current(controller.signal).then(
      (data) => {
        if (!active || controller.signal.aborted || requestId !== requestIdRef.current) return;
        if (timeout !== undefined) window.clearTimeout(timeout);
        setState(isEmptyRef.current?.(data) ? { status: 'empty', retry } : { status: 'success', data, retry });
      },
      (error: unknown) => {
        if (!active || controller.signal.aborted || timedOut || requestId !== requestIdRef.current) return;
        if (timeout !== undefined) window.clearTimeout(timeout);
        setState({ status: 'error', error, retry });
      },
    );

    return () => {
      active = false;
      controller.abort();
      if (timeout !== undefined) window.clearTimeout(timeout);
    };
  }, [attempt, enabled, retry, timeoutMs]);

  return state;
}
