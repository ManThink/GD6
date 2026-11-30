import { useApi } from '../../api/context';
import type { CellularStatus, EthernetStatus, WifiStatus, WireGuardStatus } from '../../api/types';
import { useAuth } from '../../app/AuthProvider';
import { usePageNavigation, type PageNavigate } from '../../app/PageNavigation';
import type { RouteKey } from '../../app/routes';
import { useGatewayStatus } from '../../app/StatusProvider';
import { StatusPill } from '../../components/Form';
import { Icon, type IconName } from '../../components/Icon';
import { useAsyncResource, type AsyncResourceState } from '../../hooks/useAsyncResource';
import { useI18n } from '../../i18n/I18nProvider';
import { wireguardStatePresentation } from '../wireguard/WireGuardPage';
import { cellularAsyncStateKey, cellularRegistrationKey, cellularSimKey, dhcpModeKey, technicalErrorDetail } from './cellularPresentation';

interface LinkCardProps {
  title: string;
  icon: IconName;
  route: RouteKey;
  active: boolean;
  ipLabel: string;
  ip?: string;
  rows: readonly [string, string][];
  onNavigate: (route: RouteKey) => void;
}

function LinkCard({ title, icon, route, active, ipLabel, ip, rows, onNavigate }: LinkCardProps) {
  const { t } = useI18n();
  return (
    <article className={active ? 'network-card active' : 'network-card'}>
      <header><h2><span className="card-title-content"><Icon name={icon} />{title}</span></h2>{active ? <StatusPill kind="success">{t('network.currentUplink')}</StatusPill> : null}</header>
      <div className="network-card-body">
        <p className="network-ip-label">{ipLabel}</p><p className="network-ip">{ip || '—'}</p>
        <dl>{rows.map(([label, value]) => <div key={label}><dt>{label}</dt><dd>{value}</dd></div>)}</dl>
        <button type="button" className="wc-btn ghost sm" aria-label={`${title} ${t('network.enterSettings')}`} onClick={() => onNavigate(route)}>{t('network.enterSettings')} →</button>
      </div>
    </article>
  );
}

function EthernetCard({ ethernet, active, onNavigate }: { ethernet: EthernetStatus; active: boolean; onNavigate: (route: RouteKey) => void }) {
  const { t } = useI18n();
  return <LinkCard title={t('network.ethernetTitle')} icon="globe" route="ethernet" active={active} ipLabel={t('network.effectiveIp')} ip={ethernet.connected ? ethernet.ip : undefined} rows={[
    [t('network.state'), ethernet.connected ? t('network.connected') : ethernet.power_on ? t('network.disconnected') : t('network.poweredOff')],
    [t('network.method'), ethernet.connected ? t(dhcpModeKey(ethernet.is_dhcp)) : '—'],
    ['MAC', ethernet.mac || '—'],
  ]} onNavigate={onNavigate} />;
}

function WifiCard({ wifi, active, onNavigate }: { wifi: WifiStatus; active: boolean; onNavigate: (route: RouteKey) => void }) {
  const { t } = useI18n();
  return <LinkCard title="Wi-Fi" icon="wifi" route="wifi" active={active} ipLabel={wifi.sta_connected ? t('network.staIp') : t('network.apIp')} ip={wifi.sta_connected ? wifi.sta_ip : wifi.ip} rows={[
    [t('network.wifiAp'), wifi.started ? wifi.ssid : t('network.notStarted')],
    [t('network.connectedDevices'), `${wifi.connected_stations} ${t('network.clients')}`],
    [t('network.wifiSta'), wifi.sta_connected ? `${wifi.sta_ssid} (${wifi.sta_rssi} dBm)` : t('network.notEnabled')],
  ]} onNavigate={onNavigate} />;
}

function CellularCard({ state, active, onNavigate }: { state: AsyncResourceState<CellularStatus>; active: boolean; onNavigate: (route: RouteKey) => void }) {
  const { t } = useI18n();
  const title = <h2><span className="card-title-content"><Icon name="cell" />{t('network.cellularTitle')}</span></h2>;
  if (state.status === 'error') {
    const detail = technicalErrorDetail(state.error);
    return <article className="network-card"><header>{title}</header><div className="gd-empty cellular-error"><p className="cellular-error-message">{t(cellularAsyncStateKey(state.status))}</p>{detail ? <details className="technical-details"><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}<button type="button" className="wc-btn ghost sm" onClick={state.retry}>{t('network.retryCellular')}</button></div></article>;
  }
  if (state.status !== 'success') return <article className="network-card"><header>{title}</header><div className="gd-empty"><p>{t(cellularAsyncStateKey(state.status))}</p>{state.status === 'loading' ? null : <button type="button" className="wc-btn ghost sm" onClick={state.retry}>{t('network.retryCellular')}</button>}</div></article>;
  const cell = state.data;
  if (!cell.modem_present) return <article className="network-card"><header>{title}</header><div className="gd-empty">{t('network.noModuleDetected')}</div></article>;
  return <LinkCard title={t('network.cellularTitle')} icon="cell" route="cellular" active={active} ipLabel={t('network.cellularIp')} ip={cell.ppp_connected ? cell.ip : undefined} rows={[
    [t('network.sim'), t(cellularSimKey(cell.sim_state))],
    [t('network.registration'), t(cellularRegistrationKey(cell.reg_state))],
    [t('network.signal'), `${cell.signal_bars}/5 · ${cell.rssi_dbm} dBm`],
  ]} onNavigate={onNavigate} />;
}

function WireGuardCard({ state, onNavigate }: { state: AsyncResourceState<WireGuardStatus>; onNavigate: (route: RouteKey) => void }) {
  const { t } = useI18n();
  if (state.status !== 'success') {
    return (
      <LinkCard
        title="WireGuard"
        icon="vpn"
        route="wireguard"
        active={false}
        ipLabel={t('wireguard.tunnelIp')}
        rows={[[t('network.state'), state.status === 'loading' ? t('async.loading') : t('network.notEnabled')]]}
        onNavigate={onNavigate}
      />
    );
  }
  const wg = state.data;
  const pres = wireguardStatePresentation(wg.state);
  return (
    <LinkCard
      title="WireGuard"
      icon="vpn"
      route="wireguard"
      active={false}
      ipLabel={t('wireguard.tunnelIp')}
      ip={wg.enabled ? wg.interface_ip : undefined}
      rows={[
        [t('network.state'), t(pres.key)],
        [t('wireguard.routingMode'), wg.enabled ? t(wg.routing_mode === 'full' ? 'wireguard.modeFull' : 'wireguard.modeSplit') : '—'],
        [t('wireguard.endpoint'), wg.enabled ? (wg.endpoint || '—') : '—'],
      ]}
      onNavigate={onNavigate}
    />
  );
}

export interface NetworkStatusPageProps {
  onNavigate?: PageNavigate;
}

export function NetworkStatusPage({ onNavigate: explicitNavigate }: NetworkStatusPageProps = {}) {
  const api = useApi();
  const auth = useAuth();
  const onNavigate = usePageNavigation(explicitNavigate);
  const { status, error, refresh } = useGatewayStatus();
  const { t } = useI18n();
  const cellular = useAsyncResource((signal) => api.cellularStatus(signal), {
    enabled: auth.status === 'authenticated',
    isEmpty: (data) => data == null,
    timeoutMs: 10_000,
  });
  const wireguard = useAsyncResource((signal) => api.wireguardStatus(signal), {
    enabled: auth.status === 'authenticated',
    isEmpty: (data) => data == null,
    timeoutMs: 10_000,
  });
  const refreshAll = () => {
    refresh();
    cellular.retry();
    wireguard.retry();
  };

  if (!status) {
    const detail = technicalErrorDetail(error);
    return error ? <section className="async-state" role="alert"><h2>{t('async.error.title')}</h2><p>{t('async.error.message')}</p>{detail ? <details className="technical-details"><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}<button type="button" onClick={refreshAll}>{t('common.actions.retry')}</button></section> : <div className="async-state" role="status">{t('async.loading')}</div>;
  }

  const { ethernet, wifi_ap: wifi } = status;
  const cell = cellular.status === 'success' && cellular.data.modem_present ? cellular.data : null;
  const active = ethernet.connected ? 'eth' : cell?.ppp_connected ? 'cell' : wifi.sta_connected ? 'sta' : null;
  const cellularNote = cellular.status === 'success'
    ? cellular.data.modem_present
      ? [cellular.data.operator, cellular.data.access_tech].filter(Boolean).join(' ') || t('common.unknown')
      : t('network.noModule')
    : t(cellularAsyncStateKey(cellular.status));

  return (
    <div className="network-status-page">
      <h1 className="page-heading">{t('nav.netstatus')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('network.intro')}</span></div>
      <div className="network-card-grid">
        <EthernetCard ethernet={ethernet} active={active === 'eth'} onNavigate={onNavigate} />
        <WifiCard wifi={wifi} active={active === 'sta'} onNavigate={onNavigate} />
        <CellularCard state={cellular} active={active === 'cell'} onNavigate={onNavigate} />
        <WireGuardCard state={wireguard} onNavigate={onNavigate} />
      </div>

      <section className="card interface-card">
        <header className="card-header"><div><h2><span className="card-title-content"><Icon name="link" />{t('network.interfaceDetails')}</span></h2></div><div className="card-actions"><button type="button" className="wc-btn ghost sm" onClick={refreshAll}><Icon name="refresh" />{t('common.actions.refresh')}</button></div></header>
        <div className="card-body gd-scroll-x"><table className="wc-table"><thead><tr><th>{t('network.interface')}</th><th>{t('network.status')}</th><th>{t('network.ipAddress')}</th><th>{t('network.netmask')}</th><th>{t('network.gateway')}</th><th>{t('network.notes')}</th></tr></thead><tbody>
          <tr><td><b>ETH</b> <span className="gd-mut">W5500</span></td><td><StatusPill kind={ethernet.connected ? 'success' : 'neutral'}>{ethernet.connected ? 'UP' : 'DOWN'}</StatusPill></td><td className="mono">{ethernet.ip || '—'}</td><td className="mono">{ethernet.netmask || '—'}</td><td className="mono">{ethernet.gateway || '—'}</td><td>{ethernet.connected ? `${t(dhcpModeKey(ethernet.is_dhcp))} · ${ethernet.speed ?? ''} ${ethernet.duplex ?? ''}` : t('network.disconnected')}</td></tr>
          <tr><td><b>AP</b> <span className="gd-mut">{t('network.hotspot')}</span></td><td><StatusPill kind={wifi.started ? 'success' : 'neutral'}>{wifi.started ? 'UP' : 'DOWN'}</StatusPill></td><td className="mono">{wifi.ip || '—'}</td><td className="mono">255.255.255.0</td><td className="mono">—</td><td>{wifi.started ? `${wifi.ssid} · ${wifi.connected_stations} ${t('network.clients')}` : t('network.notStarted')}</td></tr>
          <tr><td><b>STA</b> <span className="gd-mut">{t('network.wifiUplink')}</span></td><td><StatusPill kind={wifi.sta_connected ? 'success' : 'neutral'}>{wifi.sta_connected ? 'UP' : 'DOWN'}</StatusPill></td><td className="mono">{wifi.sta_ip || '—'}</td><td className="mono">—</td><td className="mono">—</td><td>{wifi.sta_connected ? `${wifi.sta_ssid} · ${wifi.sta_rssi} dBm` : t('network.notEnabled')}</td></tr>
          <tr><td><b>PPP</b> <span className="gd-mut">4G</span></td><td><StatusPill kind={cell?.ppp_connected ? 'success' : 'neutral'}>{cell?.ppp_connected ? 'UP' : 'DOWN'}</StatusPill></td><td className="mono">{cell?.ip || '—'}</td><td className="mono">{cell?.netmask || '—'}</td><td className="mono">{cell?.gateway || '—'}</td><td>{cellularNote}</td></tr>
          <tr><td><b>WG0</b> <span className="gd-mut">WireGuard</span></td><td><StatusPill kind={wireguard.status === 'success' && wireguard.data.peer_up ? 'success' : 'neutral'}>{wireguard.status === 'success' && wireguard.data.peer_up ? 'UP' : 'DOWN'}</StatusPill></td><td className="mono">{wireguard.status === 'success' && wireguard.data.enabled ? (wireguard.data.interface_ip || '—') : '—'}</td><td className="mono">{wireguard.status === 'success' && wireguard.data.enabled ? '255.255.255.255' : '—'}</td><td className="mono">{wireguard.status === 'success' && wireguard.data.enabled ? (wireguard.data.endpoint_ip || '—') : '—'}</td><td>{wireguard.status === 'success' ? (wireguard.data.enabled ? `${t(wireguardStatePresentation(wireguard.data.state).key)} · ${t(wireguard.data.routing_mode === 'full' ? 'wireguard.modeFull' : 'wireguard.modeSplit')}` : t('network.notEnabled')) : t('async.loading')}</td></tr>
        </tbody></table></div>
      </section>
    </div>
  );
}
