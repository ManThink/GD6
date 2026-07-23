import { createContext, useContext, useEffect, useMemo, useState, type ReactNode } from 'react';

import { useApi } from '../api/context';
import type { GatewayStatus } from '../api/types';
import { usePolling } from '../hooks/usePolling';
import { useAuth } from './AuthProvider';

export interface GatewayStatusContextValue {
  status: GatewayStatus | null;
  error: unknown | null;
  loading: boolean;
  refresh: () => void;
}

const GatewayStatusContext = createContext<GatewayStatusContextValue | null>(null);

export interface StatusProviderProps {
  children: ReactNode;
}

export function StatusProvider({ children }: StatusProviderProps) {
  const api = useApi();
  const auth = useAuth();
  const enabled = auth.status === 'authenticated';
  const [status, setStatus] = useState<GatewayStatus | null>(null);
  const [error, setError] = useState<unknown | null>(null);

  const { refresh } = usePolling((signal) => api.status(signal), {
    intervalMs: 10_000,
    enabled,
    onData: (snapshot) => {
      setStatus(snapshot);
      setError(null);
    },
    onError: setError,
  });

  useEffect(() => {
    if (enabled) return;
    setStatus(null);
    setError(null);
  }, [enabled]);

  const value = useMemo<GatewayStatusContextValue>(
    () => ({ status, error, loading: enabled && status === null && error === null, refresh }),
    [enabled, error, refresh, status],
  );

  return <GatewayStatusContext.Provider value={value}>{children}</GatewayStatusContext.Provider>;
}

export function useGatewayStatus(): GatewayStatusContextValue {
  const value = useContext(GatewayStatusContext);
  if (!value) throw new Error('useGatewayStatus must be used within StatusProvider');
  return value;
}
