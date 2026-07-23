import { createContext, useContext, type PropsWithChildren } from 'react';

import type { GatewayApi } from './endpoints';

const ApiContext = createContext<GatewayApi | null>(null);

export interface ApiProviderProps extends PropsWithChildren {
  api: GatewayApi;
}

export function ApiProvider({ api, children }: ApiProviderProps) {
  return <ApiContext.Provider value={api}>{children}</ApiContext.Provider>;
}

export function useApi(): GatewayApi {
  const api = useContext(ApiContext);
  if (!api) throw new Error('useApi must be used inside ApiProvider');
  return api;
}
