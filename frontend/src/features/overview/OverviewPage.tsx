import { useApi } from '../../api/context';
import type { CellularStatus, WireGuardStatus } from '../../api/types';
import { useAuth } from '../../app/AuthProvider';
import { usePageNavigation, type PageNavigate } from '../../app/PageNavigation';
import type { RouteKey } from '../../app/routes';
import { useGatewayStatus } from '../../app/StatusProvider';
import { AsyncState } from '../../components/AsyncState';
import { Card, InfoGrid, InfoItem, StatusPill } from '../../components/Form';
import { Icon, type IconName } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { useAsyncResource } from '../../hooks/useAsyncResource';
import { useI18n } from '../../i18n/I18nProvider';
import { wireguardStatePresentation } from '../wireguard/WireGuardPage';
import {
  cellularAsyncStateKey,
  cellularSummaryKey,
  dhcpModeKey,
  technicalErrorDetail,
} from '../netstatus/cellularPresentation';

function formatUptime(seconds: number, units: { day: string; hour: string; minute: string }): string {
  const days = Math.floor(seconds / 86_400);
  const hours = Math.floor((seconds % 86_400) / 3_600);
  const minutes = Math.floor((seconds % 3_600) / 60);
  return [days ? `${days} ${units.day}` : '', hours ? `${hours} ${units.hour}` : '', `${minutes} ${units.minute}`]
    .filter(Boolean)
    .join(' ');
}

function formatBytes(bytes: number | undefined): string {
  if (!bytes) return '0 B';
  if (bytes >= 1_048_576) return `${(bytes / 1_048_576).toFixed(1)} MiB`;
  if (bytes >= 1_024) return `${(bytes / 1_024).toFixed(1)} KiB`;
  return `${bytes} B`;
}

// 设备控制台常由 HTTP 地址打开，此时 Clipboard API 不可用，需保留同步回退。
function legacyCopyText(text: string): boolean {
  const activeElement = document.activeElement instanceof HTMLElement ? document.activeElement : null;
  const textarea = document.createElement('textarea');
  textarea.value = text;
  textarea.setAttribute('readonly', '');
  textarea.style.position = 'fixed';
  textarea.style.left = '-9999px';
  textarea.style.opacity = '0';
  document.body.appendChild(textarea);
  textarea.focus();
  textarea.select();

  try {
    return document.execCommand('copy');
  } catch {
    return false;
  } finally {
    textarea.remove();
    activeElement?.focus();
  }
}

async function copyText(text: string): Promise<boolean> {
  if (navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      return true;
    } catch {
      // Clipboard API 被拒绝时继续尝试兼容方案。
    }
  }
  return legacyCopyText(text);
}

function CellularSummary({ state }: { state: ReturnType<typeof useAsyncResource<CellularStatus>> }) {
  const { t } = useI18n();
  if (state.status === 'error') {
    const detail = technicalErrorDetail(state.error);
    return <><AsyncState className="cellular-error" state={{ status: 'error', error: t('network.cellularLoadFailed'), retry: state.retry }}>{() => null}</AsyncState>{detail ? <details className="technical-details"><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}</>;
  }
  return (
    <AsyncState
      className="cellular-error"
      state={state}
      loading={<span className="gd-mut">{t(cellularAsyncStateKey('loading'))}</span>}
      empty={<span className="gd-mut">{t(cellularAsyncStateKey('empty'))}</span>}
    >
      {(cell) => {
        const summaryKey = cellularSummaryKey(cell);
        if (summaryKey) return <span className="gd-mut">{t(summaryKey)}</span>;
        return <>{cell.ip || '—'} <span className="gd-mut">{cell.operator} {cell.access_tech} {cell.rssi_dbm} dBm</span></>;
      }}
    </AsyncState>
  );
}

function WireGuardSummary({ state }: { state: ReturnType<typeof useAsyncResource<WireGuardStatus>> }) {
  const { t } = useI18n();
  if (state.status !== 'success') {
    return <span className="gd-mut">{state.status === 'loading' ? t('async.loading') : t('network.notEnabled')}</span>;
  }
  const wg = state.data;
  if (!wg.enabled) return <span className="gd-mut">{t('network.notEnabled')}</span>;
  const pres = wireguardStatePresentation(wg.state);
  return (
    <>
      {wg.interface_ip || '—'}{' '}
      <span className="gd-mut">
        {t(pres.key)} · {t(wg.routing_mode === 'full' ? 'wireguard.modeFull' : 'wireguard.modeSplit')}
      </span>
    </>
  );
}

const QUICK_ROUTES = ['ethernet', 'lns', 'radio', 'logs'] as const satisfies readonly RouteKey[];
type QuickRoute = (typeof QUICK_ROUTES)[number];

const QUICK_ICONS = {
  ethernet: 'globe',
  lns: 'ns',
  radio: 'radio',
  logs: 'log',
} as const satisfies Record<QuickRoute, IconName>;

function CardTitle({ icon, children }: { icon: IconName; children: string }) {
  return <span className="card-title-content"><Icon name={icon} />{children}</span>;
}

export interface OverviewPageProps {
  onNavigate?: PageNavigate;
}

export function OverviewPage({ onNavigate: explicitNavigate }: OverviewPageProps = {}) {
  const api = useApi();
  const auth = useAuth();
  const onNavigate = usePageNavigation(explicitNavigate);
  const { status, error, refresh } = useGatewayStatus();
  const { t } = useI18n();
  const { pushToast } = useToast();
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

  if (!status) {
    const detail = technicalErrorDetail(error);
    return error ? (
      <section className="async-state" role="alert"><h2>{t('async.error.title')}</h2><p>{t('async.error.message')}</p>{detail ? <details className="technical-details"><summary>{t('async.technicalDetails')}</summary><code>{detail}</code></details> : null}<button type="button" onClick={refresh}>{t('common.actions.retry')}</button></section>
    ) : <div className="async-state" role="status">{t('async.loading')}</div>;
  }

  const { system, ethernet, wifi_ap: wifi, lora, spiffs } = status;
  const heapUsed = Math.max(0, system.total_heap - system.free_heap);
  const heapPercent = system.total_heap ? Math.round((heapUsed / system.total_heap) * 100) : 0;
  const spiffsPercent = spiffs.total_bytes ? Math.round((spiffs.used_bytes / spiffs.total_bytes) * 100) : 0;
  const driver = lora.driver === 'station' ? 'BasicStation' : 'Packet Forwarder';
  const quickCopy = {
    ethernet: [t('overview.quickEthernet'), t('overview.quickEthernetDetail')],
    lns: [t('overview.quickLns'), t('overview.quickLnsDetail')],
    radio: [t('overview.quickRadio'), `${lora.region ?? '—'} · ${t('overview.quickRadioDetail')}`],
    logs: [t('overview.quickLogs'), t('overview.quickLogsDetail')],
  } as const;
  const gatewayEui = lora.gateway_id ?? '';
  const copyGatewayEui = async () => {
    if (!gatewayEui) return;
    const copied = await copyText(gatewayEui);
    pushToast({
      kind: copied ? 'success' : 'error',
      title: t(copied ? 'overview.copyGatewayEuiSuccess' : 'overview.copyGatewayEuiFailed'),
    });
  };

  return (
    <div className="overview-page">
      <h1 className="page-heading">{t('nav.overview')}</h1>
      {auth.authState?.using_default ? (
        <div className="wc-callout warn" role="alert">
          <Icon name="alert" />
          <span><b>{t('overview.defaultPasswordTitle')}</b> {t('overview.defaultPasswordMessage')} <button type="button" className="wc-btn ghost sm overview-warning-action" onClick={() => onNavigate('users')}>{t('nav.users')}</button></span>
        </div>
      ) : null}
      <div className="wc-oneliner"><Icon name="info" /><span>{t('overview.intro')}</span></div>

      <Card title={<CardTitle icon="chip">{t('overview.deviceInfo')}</CardTitle>}>
        <InfoGrid>
          <InfoItem label={t('shell.gatewayEui')} value={<span className="eui-with-copy"><span className="mono">{gatewayEui || '—'}</span><button type="button" className="wc-btn ghost sm icon-only" aria-label={t('overview.copyGatewayEui')} disabled={!gatewayEui} onClick={() => void copyGatewayEui()}><Icon name="copy" /></button></span>} />
          <InfoItem label={t('overview.model')} value={system.model ?? '—'} />
          <InfoItem label={t('overview.region')} value={<span className="gd-lock"><Icon name="lock" /><span className="mono">{lora.region ?? '—'}</span></span>} />
          <InfoItem label={t('overview.firmware')} value={system.firmware ? `v${system.firmware}` : '—'} />
          <InfoItem label={t('overview.buildDate')} value={system.build_date ?? '—'} />
          <InfoItem label={t('overview.chip')} value={system.chip_model} />
          <InfoItem label="ESP-IDF" value={system.sdk_version} />
          <InfoItem label={t('overview.uptime')} value={formatUptime(system.uptime_seconds, { day: t('units.day'), hour: t('units.hour'), minute: t('units.minute') })} />
        </InfoGrid>
      </Card>

      <h2 className="wc-sec-title">{t('overview.quickActions')}</h2>
      <div className="wc-quick">
        {QUICK_ROUTES.map((route) => (
          <button className="wc-quick-item" type="button" key={route} onClick={() => onNavigate(route)}>
            <span className="ic"><Icon name={QUICK_ICONS[route]} /></span>
            <span className="t">{quickCopy[route][0]}</span>
            <span className="d">{quickCopy[route][1]}</span>
          </button>
        ))}
      </div>

      <div className="gd-split overview-split">
        <div className="overview-primary">
          <Card
            title={<CardTitle icon="ns">{t('overview.loraTitle')}</CardTitle>}
            actions={<button type="button" className="wc-btn ghost sm" onClick={() => onNavigate('lns')}>{t('overview.configureLora')}</button>}
          >
            <InfoGrid>
              <InfoItem label={t('overview.uplinkDriver')} value={driver} />
              <InfoItem label={t('overview.forwarderStatus')} value={<StatusPill kind={!lora.running ? 'error' : lora.connected ? 'success' : 'warning'}>{!lora.running ? t('shell.loraStopped') : lora.connected ? t('overview.connectedLns') : t('shell.loraDisconnected')}</StatusPill>} />
              <InfoItem className="span2" label={t('overview.server')} value={lora.server_address ?? '—'} />
              <InfoItem label={t('overview.uplinkPort')} value={lora.serv_port_up ?? '—'} />
              <InfoItem label={t('overview.downlinkPort')} value={lora.serv_port_down ?? '—'} />
            </InfoGrid>
          </Card>
          <Card
            title={<CardTitle icon="link">{t('overview.networkLinks')}</CardTitle>}
            actions={<button type="button" className="wc-btn ghost sm" onClick={() => onNavigate('netstatus')}>{t('overview.viewNetworkDetails')}</button>}
          >
            <div className="gd-row"><span className="k gd-inline"><Icon name="globe" />{t('network.ethernet')}</span><span className="v">{ethernet.connected ? <>{ethernet.ip || '—'} <span className="gd-mut">{t(dhcpModeKey(ethernet.is_dhcp))}</span></> : t('common.state.offline')}</span></div>
            <div className="gd-row"><span className="k gd-inline"><Icon name="wifi" />{t('network.wifiAp')}</span><span className="v">{wifi.started ? <>{wifi.ssid} · {wifi.ip || '—'} <span className="gd-mut">{wifi.connected_stations} {t('network.clients')}</span></> : t('common.state.disabled')}</span></div>
            <div className="gd-row"><span className="k gd-inline"><Icon name="wifi" />{t('network.wifiSta')}</span><span className="v">{wifi.sta_connected ? `${wifi.sta_ssid} · ${wifi.sta_ip || '—'} · ${wifi.sta_rssi} dBm` : t('network.notEnabled')}</span></div>
            <div className="gd-row"><span className="k gd-inline"><Icon name="cell" />{t('network.cellular')}</span><div className="v"><CellularSummary state={cellular} /></div></div>
            <div className="gd-row"><span className="k gd-inline"><Icon name="vpn" />WireGuard</span><div className="v"><WireGuardSummary state={wireguard} /></div></div>
          </Card>
        </div>
        <Card title={<CardTitle icon="pulse">{t('overview.health')}</CardTitle>}>
          <div className="health-meter"><div className="gd-row"><span className="k">{t('overview.heap')}</span><span className="v">{heapPercent}%</span></div><div className="gd-prog"><i style={{ width: `${heapPercent}%` }} /></div><p>{t('overview.used')} {formatBytes(heapUsed)} / {formatBytes(system.total_heap)}</p></div>
          <div className="health-meter"><div className="gd-row"><span className="k">{t('overview.spiffs')}</span><span className="v">{spiffsPercent}%</span></div><div className="gd-prog"><i style={{ width: `${spiffsPercent}%` }} /></div><p>{t('overview.used')} {formatBytes(spiffs.used_bytes)} / {formatBytes(spiffs.total_bytes)}</p></div>
        </Card>
      </div>
    </div>
  );
}
