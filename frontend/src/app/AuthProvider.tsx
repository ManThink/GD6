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

import { useApi } from '../api/context';
import type { AuthState } from '../api/types';
import { parseRoute, type RouteKey } from './routes';

export type AuthStatus = 'checking' | 'anonymous' | 'authenticated';

export interface AuthContextValue {
  status: AuthStatus;
  authState: AuthState | null;
  desiredRoute: RouteKey;
  login: (password: string) => Promise<RouteKey>;
  logout: () => Promise<void>;
  rememberRoute: (route: RouteKey) => void;
}

const AuthContext = createContext<AuthContextValue | null>(null);

function currentRoute(): RouteKey {
  return typeof window === 'undefined' ? 'overview' : parseRoute(window.location.hash);
}

export interface AuthProviderProps {
  children: ReactNode;
}

export function AuthProvider({ children }: AuthProviderProps) {
  const api = useApi();
  const mounted = useRef(false);
  const requestId = useRef(0);
  const [status, setStatus] = useState<AuthStatus>('checking');
  const [authState, setAuthState] = useState<AuthState | null>(null);
  const [desiredRoute, setDesiredRoute] = useState<RouteKey>(currentRoute);

  const becomeAnonymous = useCallback(() => {
    requestId.current += 1;
    setDesiredRoute(currentRoute());
    api.setToken(null);
    setAuthState(null);
    setStatus('anonymous');
  }, [api]);

  useEffect(() => {
    mounted.current = true;
    const savedTheme = window.localStorage.getItem('gd6.theme');
    if (savedTheme === 'light' || savedTheme === 'dark') {
      document.documentElement.setAttribute('data-theme', savedTheme);
    }
    return () => {
      mounted.current = false;
      requestId.current += 1;
    };
  }, []);

  useEffect(() => api.onUnauthorized(becomeAnonymous), [api, becomeAnonymous]);

  useEffect(() => {
    const token = api.token();
    if (!token) {
      setStatus('anonymous');
      return;
    }

    const id = ++requestId.current;
    setStatus('checking');
    void api.authState().then(
      (state) => {
        if (!mounted.current || requestId.current !== id) return;
        setAuthState(state);
        setStatus('authenticated');
      },
      () => {
        if (!mounted.current || requestId.current !== id) return;
        becomeAnonymous();
      },
    );
  }, [api, becomeAnonymous]);

  const login = useCallback(
    async (password: string): Promise<RouteKey> => {
      const id = ++requestId.current;
      const response = await api.login(password);
      if (!mounted.current || requestId.current !== id) throw new Error('Authentication was cancelled');
      api.setToken(response.token);

      try {
        const state = await api.authState();
        if (!mounted.current || requestId.current !== id) throw new Error('Authentication was cancelled');
        setAuthState(state);
        setStatus('authenticated');
        return desiredRoute;
      } catch (error) {
        if (mounted.current && requestId.current === id) becomeAnonymous();
        throw error;
      }
    },
    [api, becomeAnonymous, desiredRoute],
  );

  const logout = useCallback(async (): Promise<void> => {
    requestId.current += 1;
    try {
      await api.logout();
    } catch {
      // Local session cleanup is authoritative even when the device is already offline.
    } finally {
      if (mounted.current) becomeAnonymous();
    }
  }, [api, becomeAnonymous]);

  const rememberRoute = useCallback((route: RouteKey) => setDesiredRoute(route), []);

  const value = useMemo<AuthContextValue>(
    () => ({ status, authState, desiredRoute, login, logout, rememberRoute }),
    [authState, desiredRoute, login, logout, rememberRoute, status],
  );

  return <AuthContext.Provider value={value}>{children}</AuthContext.Provider>;
}

export function useAuth(): AuthContextValue {
  const value = useContext(AuthContext);
  if (!value) throw new Error('useAuth must be used within AuthProvider');
  return value;
}
