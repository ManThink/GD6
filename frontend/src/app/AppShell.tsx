import { useEffect, useMemo, useRef, useState, type ReactNode } from 'react';

import { useApi } from '../api/context';
import type { GatewayStatus } from '../api/types';
import { Icon } from '../components/Icon';
import { PageErrorBoundary } from '../components/PageErrorBoundary';
import { StatusPill, type StatusKind } from '../components/Form';
import { useConfirm } from '../components/Dialog';
import { useToast } from '../components/Toast';
import { useI18n } from '../i18n/I18nProvider';
import { LANGUAGES, type Language } from '../i18n/catalog';
import { useAuth } from './AuthProvider';
import { PageNavigationProvider } from './PageNavigation';
import { ROUTES, routeHash, type NavigationGroup, type RouteKey } from './routes';
import { useGatewayStatus } from './StatusProvider';

type Theme = 'light' | 'dark';

const GROUPS: readonly NavigationGroup[] = ['status', 'lorawan', 'network', 'system'];

function savedTheme(): Theme {
  if (typeof window === 'undefined') return 'light';
  const saved = window.localStorage.getItem('gd6.theme');
  if (saved === 'light' || saved === 'dark') return saved;
  return window.matchMedia?.('(prefers-color-scheme: dark)').matches ? 'dark' : 'light';
}

function useMediaQuery(query: string): boolean {
  const [matches, setMatches] = useState(() => window.matchMedia?.(query).matches ?? false);

  useEffect(() => {
    const media = window.matchMedia?.(query);
    if (!media) return;
    const update = (event: MediaQueryListEvent) => setMatches(event.matches);
    setMatches(media.matches);
    media.addEventListener('change', update);
    return () => media.removeEventListener('change', update);
  }, [query]);

  return matches;
}

export function selectLocalIp(status: GatewayStatus | null): string {
  if (!status) return '—';
  if (status.ethernet.connected && status.ethernet.ip) return status.ethernet.ip;
  if (status.wifi_ap.sta_connected && status.wifi_ap.sta_ip) return status.wifi_ap.sta_ip;
  return status.wifi_ap.ip || '—';
}

function loraPresentation(status: GatewayStatus | null, t: ReturnType<typeof useI18n>['t']): {
  kind: StatusKind;
  label: string;
} {
  if (!status) return { kind: 'neutral', label: '—' };
  if (!status.lora.running) return { kind: 'error', label: t('shell.loraStopped') };
  if (!status.lora.connected) return { kind: 'warning', label: t('shell.loraDisconnected') };
  return { kind: 'success', label: t('shell.loraConnected') };
}

export interface AppShellProps {
  activeRoute: RouteKey;
  onNavigate: (route: RouteKey) => void;
  children: ReactNode;
}

export function AppShell({ activeRoute, onNavigate, children }: AppShellProps) {
  const api = useApi();
  const auth = useAuth();
  const { status } = useGatewayStatus();
  const { language, setLanguage, t } = useI18n();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const [theme, setTheme] = useState<Theme>(savedTheme);
  const [navigationOpen, setNavigationOpen] = useState(false);
  const narrowViewport = useMediaQuery('(max-width: 900px)');
  const mainRef = useRef<HTMLElement | null>(null);
  const menuButtonRef = useRef<HTMLButtonElement | null>(null);
  const navigationRef = useRef<HTMLElement | null>(null);

  useEffect(() => {
    document.documentElement.setAttribute('data-theme', theme);
    window.localStorage.setItem('gd6.theme', theme);
  }, [theme]);

  useEffect(() => {
    if (!narrowViewport || !navigationOpen) return;
    navigationRef.current?.querySelector<HTMLElement>('a[href]')?.focus();
    const closeOnEscape = (event: KeyboardEvent) => {
      if (event.key !== 'Escape') return;
      setNavigationOpen(false);
      menuButtonRef.current?.focus();
    };
    document.addEventListener('keydown', closeOnEscape);
    return () => document.removeEventListener('keydown', closeOnEscape);
  }, [narrowViewport, navigationOpen]);

  useEffect(() => {
    if (!narrowViewport) setNavigationOpen(false);
  }, [narrowViewport]);

  const activeDefinition = useMemo(
    () => ROUTES.find(({ key }) => key === activeRoute) ?? ROUTES[0],
    [activeRoute],
  );
  const lora = loraPresentation(status, t);
  const navigationVisible = !narrowViewport || navigationOpen;
  const themeTargetLabel = theme === 'dark' ? t('shell.switchToLight') : t('shell.switchToDark');

  const navigate = (route: RouteKey) => {
    auth.rememberRoute(route);
    setNavigationOpen(false);
    onNavigate(route);
    mainRef.current?.focus();
  };

  const closeNavigation = () => {
    setNavigationOpen(false);
    menuButtonRef.current?.focus();
  };

  const reboot = async () => {
    const accepted = await confirm({
      title: t('confirm.reboot.title'),
      message: t('confirm.reboot.message'),
      confirmLabel: t('confirm.reboot.action'),
      kind: 'danger',
    });
    if (!accepted) return;
    try {
      await api.restart('system');
      pushToast({ kind: 'info', title: t('shell.rebooting'), message: t('shell.rebootingDetail') });
    } catch (error) {
      const detail = error instanceof Error ? error.message.trim() : '';
      pushToast({
        kind: 'error',
        title: t('shell.rebootFailed'),
        message: <><span className="toast-primary-message">{t('shell.rebootFailedDetail')}</span>{detail ? <span className="toast-technical-detail"><span>{t('async.technicalDetails')}</span><code>{detail}</code></span> : null}</>,
      });
    }
  };

  return (
    <div className="wc-app">
      <a
        className="skip-link"
        href="#page-content"
        onClick={(event) => {
          event.preventDefault();
          mainRef.current?.focus();
        }}
      >
        {t('shell.skipToContent')}
      </a>
      {narrowViewport ? <button
        ref={menuButtonRef}
        className="wc-mobile-menu wc-btn ghost sm"
        type="button"
        aria-label={navigationOpen ? t('shell.closeNavigation') : t('shell.openNavigation')}
        aria-expanded={navigationOpen}
        aria-controls="primary-navigation"
        onClick={() => navigationOpen ? closeNavigation() : setNavigationOpen(true)}
      >
        <Icon name="menu" />
      </button> : null}
      {narrowViewport && navigationOpen ? (
        <button
          type="button"
          className="wc-nav-scrim"
          aria-label={t('shell.closeNavigation')}
          onClick={closeNavigation}
        />
      ) : null}
      {navigationVisible ? <aside className={narrowViewport && navigationOpen ? 'wc-aside open' : 'wc-aside'}>
        <div className="wc-brand">
          <span className="gd-logo" role="img" aria-label="gwTool" />
          <div>
            <div className="name">{t('app.brand')}</div>
            <div className="sub">{status?.system.model ?? 'GD6'} · LoRaWAN Gateway</div>
          </div>
        </div>
        <nav ref={navigationRef} id="primary-navigation" className="wc-nav" aria-label={t('shell.mainNavigation')}>
          {GROUPS.map((group) => {
            const routes = ROUTES.filter((route) => route.group === group);
            return (
              <div className="wc-nav-group" key={group}>
                <div className="wc-nav-label">{t(`nav.group.${group}`)}</div>
                {routes.map((route) => (
                  <a
                    key={route.key}
                    className={route.key === activeRoute ? 'wc-nav-item active' : 'wc-nav-item'}
                    href={routeHash(route.key)}
                    aria-current={route.key === activeRoute ? 'page' : undefined}
                    onClick={(event) => {
                      event.preventDefault();
                      navigate(route.key);
                    }}
                  >
                    <Icon name={route.icon} />
                    <span>{t(route.labelKey)}</span>
                  </a>
                ))}
              </div>
            );
          })}
        </nav>
        <div className="wc-aside-foot">
          {t('shell.firmware')} <span>v{status?.system.firmware ?? '—'}</span>
          {status?.system.chip_model ? ` · ${status.system.chip_model}` : ''}
        </div>
      </aside> : null}

      <div className="wc-main">
        <header className="wc-header">
          <div className="wc-page-title">{t(activeDefinition.labelKey)}</div>
          <div className="wc-topbar">
            <StatusPill kind={lora.kind}>{lora.label}</StatusPill>
            <span className="wc-chip"><span className="k">{t('shell.localIp')}</span><span className="v">{selectLocalIp(status)}</span></span>
            <span className="wc-chip"><span className="k">{t('shell.gatewayEui')}</span><span className="v">{status?.lora.gateway_id ?? '—'}</span></span>
            <span className="wc-vline" aria-hidden="true" />
            <label className="visually-hidden" htmlFor="shell-language">{t('shell.language')}</label>
            <select
              id="shell-language"
              className="wc-select gd-langsel"
              value={language}
              onChange={(event) => setLanguage(event.currentTarget.value as Language)}
            >
              {LANGUAGES.map((item) => <option key={item} value={item}>{t(`language.${item}`)}</option>)}
            </select>
            <button className="wc-btn ghost sm icon-only" type="button" title={themeTargetLabel} aria-label={themeTargetLabel} aria-pressed={theme === 'dark'} onClick={() => setTheme((value) => value === 'dark' ? 'light' : 'dark')}>
              <Icon name="theme" />
            </button>
            <button className="wc-btn ghost sm" type="button" onClick={() => void reboot()}><Icon name="reboot" />{t('shell.reboot')}</button>
            <button className="wc-btn ghost sm" type="button" onClick={() => void auth.logout()}><Icon name="logout" />{t('shell.logout')}</button>
          </div>
        </header>
        <div className="wc-content">
          <main id="page-content" className="wc-container" ref={mainRef} tabIndex={-1}>
            <PageNavigationProvider onNavigate={navigate}>
              <PageErrorBoundary key={activeRoute}>{children}</PageErrorBoundary>
            </PageNavigationProvider>
          </main>
        </div>
      </div>
    </div>
  );
}
