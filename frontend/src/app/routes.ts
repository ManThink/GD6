import type { TranslationKey } from '../i18n/catalog';

export const ROUTE_KEYS = [
  'overview',
  'lns',
  'radio',
  'netstatus',
  'ethernet',
  'wifi',
  'cellular',
  'wireguard',
  'ntp',
  'logs',
  'firmware',
  'files',
  'users',
  'remote',
] as const;

export type RouteKey = (typeof ROUTE_KEYS)[number];
export type NavigationGroup = 'status' | 'lorawan' | 'network' | 'system';
export type RouteIcon =
  | 'overview'
  | 'server'
  | 'radio'
  | 'link'
  | 'globe'
  | 'wifi'
  | 'cell'
  | 'vpn'
  | 'clock'
  | 'log'
  | 'firmware'
  | 'file'
  | 'shield'
  | 'cloud';

export interface RouteDefinition {
  readonly key: RouteKey;
  readonly labelKey: TranslationKey;
  readonly icon: RouteIcon;
  readonly group: NavigationGroup;
}

const LEGACY: Readonly<Record<string, RouteKey>> = {
  system: 'overview',
  lte: 'cellular',
};

export const ROUTES = [
  { key: 'overview', labelKey: 'nav.overview', icon: 'overview', group: 'status' },
  { key: 'lns', labelKey: 'nav.lns', icon: 'server', group: 'lorawan' },
  { key: 'radio', labelKey: 'nav.radio', icon: 'radio', group: 'lorawan' },
  { key: 'netstatus', labelKey: 'nav.netstatus', icon: 'link', group: 'network' },
  { key: 'ethernet', labelKey: 'nav.ethernet', icon: 'globe', group: 'network' },
  { key: 'wifi', labelKey: 'nav.wifi', icon: 'wifi', group: 'network' },
  { key: 'cellular', labelKey: 'nav.cellular', icon: 'cell', group: 'network' },
  { key: 'wireguard', labelKey: 'nav.wireguard', icon: 'vpn', group: 'network' },
  { key: 'ntp', labelKey: 'nav.ntp', icon: 'clock', group: 'network' },
  { key: 'logs', labelKey: 'nav.logs', icon: 'log', group: 'system' },
  { key: 'firmware', labelKey: 'nav.firmware', icon: 'firmware', group: 'system' },
  { key: 'files', labelKey: 'nav.files', icon: 'file', group: 'system' },
  { key: 'users', labelKey: 'nav.users', icon: 'shield', group: 'system' },
  { key: 'remote', labelKey: 'nav.remote', icon: 'cloud', group: 'system' },
] as const satisfies readonly RouteDefinition[];

const ROUTE_SET: ReadonlySet<string> = new Set(ROUTES.map(({ key }) => key));

export function parseRoute(hash: string): RouteKey {
  const raw = hash.replace(/^#\/?/, '');
  if (Object.prototype.hasOwnProperty.call(LEGACY, raw)) return LEGACY[raw] as RouteKey;
  return ROUTE_SET.has(raw) ? (raw as RouteKey) : 'overview';
}

export const routeHash = (route: RouteKey): string => `#/${route}`;
