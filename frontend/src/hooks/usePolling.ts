import { useCallback, useEffect, useRef } from 'react';

export interface PollingOptions<T> {
  intervalMs: number;
  enabled?: boolean;
  onData?: (data: T) => void;
  onError?: (error: unknown) => void;
}

export interface PollingControls {
  refresh: () => void;
}

export function usePolling<T>(
  poll: (signal: AbortSignal) => Promise<T>,
  { intervalMs, enabled = true, onData, onError }: PollingOptions<T>,
): PollingControls {
  const pollRef = useRef(poll);
  const onDataRef = useRef(onData);
  const onErrorRef = useRef(onError);
  const controllerRef = useRef<AbortController | null>(null);
  const requestIdRef = useRef(0);
  const activeRef = useRef(false);

  pollRef.current = poll;
  onDataRef.current = onData;
  onErrorRef.current = onError;

  const run = useCallback(() => {
    if (!activeRef.current) return;
    controllerRef.current?.abort();
    const controller = new AbortController();
    const requestId = ++requestIdRef.current;
    controllerRef.current = controller;

    void pollRef.current(controller.signal).then(
      (data) => {
        if (!activeRef.current || controller.signal.aborted || requestId !== requestIdRef.current) return;
        onDataRef.current?.(data);
      },
      (error: unknown) => {
        if (!activeRef.current || controller.signal.aborted || requestId !== requestIdRef.current) return;
        onErrorRef.current?.(error);
      },
    );
  }, []);

  useEffect(() => {
    activeRef.current = enabled;
    if (!enabled) {
      controllerRef.current?.abort();
      controllerRef.current = null;
      return;
    }

    run();
    const interval = window.setInterval(run, Math.max(1, intervalMs));
    return () => {
      activeRef.current = false;
      window.clearInterval(interval);
      controllerRef.current?.abort();
      controllerRef.current = null;
    };
  }, [enabled, intervalMs, run]);

  return { refresh: run };
}
