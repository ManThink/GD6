import { useEffect, useState, type ComponentType } from 'react';

import { ApiClient } from '../api/client';
import { ApiProvider } from '../api/context';
import { createGatewayApi, type GatewayApi } from '../api/endpoints';
import { DialogProvider } from '../components/Dialog';
import { ToastProvider } from '../components/Toast';
import { CellularPage } from '../features/cellular/CellularPage';
import { EthernetPage } from '../features/ethernet/EthernetPage';
import { FilesPage } from '../features/files/FilesPage';
import { FirmwarePage } from '../features/firmware/FirmwarePage';
import { LnsPage } from '../features/lns/LnsPage';
import { LoginPage } from '../features/login/LoginPage';
import { LogsPage } from '../features/logs/LogsPage';
import { NetworkStatusPage } from '../features/netstatus/NetworkStatusPage';
import { NtpPage } from '../features/ntp/NtpPage';
import { OverviewPage } from '../features/overview/OverviewPage';
import { RadioPage } from '../features/radio/RadioPage';
import { RemotePage } from '../features/remote/RemotePage';
import { UsersPage } from '../features/users/UsersPage';
import { WifiPage } from '../features/wifi/WifiPage';
import { WireGuardPage } from '../features/wireguard/WireGuardPage';
import { I18nProvider, useI18n } from '../i18n/I18nProvider';
import { AppShell } from './AppShell';
import { AuthProvider, useAuth } from './AuthProvider';
import { parseRoute, routeHash, type RouteKey } from './routes';
import { StatusProvider } from './StatusProvider';

const PAGES: Record<RouteKey, ComponentType> = {
  overview: OverviewPage,
  lns: LnsPage,
  radio: RadioPage,
  netstatus: NetworkStatusPage,
  ethernet: EthernetPage,
  wifi: WifiPage,
  cellular: CellularPage,
  wireguard: WireGuardPage,
  ntp: NtpPage,
  logs: LogsPage,
  firmware: FirmwarePage,
  files: FilesPage,
  users: UsersPage,
  remote: RemotePage,
};

const productionApi = createGatewayApi(new ApiClient());

function canonicalRoute(): RouteKey {
  const route = parseRoute(window.location.hash);
  const canonical = routeHash(route);
  if (window.location.hash !== canonical) window.history.replaceState(null, '', canonical);
  return route;
}

function AuthenticatedApp() {
  const auth = useAuth();
  const { t } = useI18n();
  const [route, setRoute] = useState<RouteKey>(() => parseRoute(window.location.hash));

  useEffect(() => {
    const updateRoute = () => setRoute(canonicalRoute());
    updateRoute();
    window.addEventListener('hashchange', updateRoute);
    return () => window.removeEventListener('hashchange', updateRoute);
  }, []);

  if (auth.status === 'checking') {
    return <main className="async-state" role="status">{t('async.loading')}</main>;
  }
  if (auth.status === 'anonymous') return <LoginPage />;

  const CurrentPage = PAGES[route];
  const navigate = (nextRoute: RouteKey) => {
    auth.rememberRoute(nextRoute);
    const hash = routeHash(nextRoute);
    if (window.location.hash === hash) {
      setRoute(nextRoute);
    } else {
      window.location.hash = hash;
    }
  };

  return (
    <StatusProvider>
      <AppShell activeRoute={route} onNavigate={navigate}>
        <CurrentPage />
      </AppShell>
    </StatusProvider>
  );
}

export interface AppProps {
  api?: GatewayApi;
}

export function App({ api = productionApi }: AppProps) {
  return (
    <ApiProvider api={api}>
      <I18nProvider>
        <ToastProvider>
          <DialogProvider>
            <AuthProvider>
              <AuthenticatedApp />
            </AuthProvider>
          </DialogProvider>
        </ToastProvider>
      </I18nProvider>
    </ApiProvider>
  );
}
