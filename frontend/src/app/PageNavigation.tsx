import { createContext, useContext, type ComponentType, type ReactNode } from 'react';

import type { RouteKey } from './routes';

export type PageComponent = ComponentType;
export type PageNavigate = (route: RouteKey) => void;

const PageNavigationContext = createContext<PageNavigate | null>(null);

export interface PageNavigationProviderProps {
  children: ReactNode;
  onNavigate: PageNavigate;
}

export function PageNavigationProvider({ children, onNavigate }: PageNavigationProviderProps) {
  return <PageNavigationContext.Provider value={onNavigate}>{children}</PageNavigationContext.Provider>;
}

export function usePageNavigation(explicitNavigate?: PageNavigate): PageNavigate {
  const navigate = useContext(PageNavigationContext);
  if (explicitNavigate) return explicitNavigate;
  if (!navigate) throw new Error('usePageNavigation must be used within PageNavigationProvider');
  return navigate;
}
