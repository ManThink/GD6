import type { CellularRegistrationState, CellularSimState, CellularStatus } from '../../api/types';
import type { TranslationKey } from '../../i18n/catalog';

const SIM_KEYS = {
  absent: 'network.simAbsent',
  pin_required: 'network.simPinRequired',
  ready: 'network.simReady',
  error: 'network.simError',
  unknown: 'network.simUnknown',
} as const satisfies Record<CellularSimState, TranslationKey>;

const REGISTRATION_KEYS = {
  not_registered: 'network.regNotRegistered',
  searching: 'network.regSearching',
  denied: 'network.regDenied',
  home: 'network.regHome',
  roaming: 'network.regRoaming',
  unknown: 'network.regUnknown',
} as const satisfies Record<CellularRegistrationState, TranslationKey>;

export function cellularSimKey(state: CellularSimState): TranslationKey {
  return SIM_KEYS[state];
}

export function cellularRegistrationKey(state: CellularRegistrationState): TranslationKey {
  return REGISTRATION_KEYS[state];
}

export function dhcpModeKey(isDhcp: boolean | undefined): TranslationKey {
  if (isDhcp === true) return 'network.autoDhcp';
  if (isDhcp === false) return 'network.manualStatic';
  return 'common.unknown';
}

export function cellularSummaryKey(
  status: Pick<CellularStatus, 'modem_present' | 'sim_state' | 'reg_state' | 'ppp_connected'>,
): TranslationKey | null {
  if (!status.modem_present) return 'network.noModule';
  if (status.sim_state !== 'ready') return cellularSimKey(status.sim_state);
  if (status.reg_state !== 'home' && status.reg_state !== 'roaming') {
    return cellularRegistrationKey(status.reg_state);
  }
  if (!status.ppp_connected) return 'network.registeredNotConnected';
  return null;
}

type CellularAsyncStatus = 'loading' | 'error' | 'timeout' | 'empty';

const CELLULAR_ASYNC_KEYS = {
  loading: 'async.loading',
  error: 'network.cellularLoadFailed',
  timeout: 'async.timeout.message',
  empty: 'async.empty.message',
} as const satisfies Record<CellularAsyncStatus, TranslationKey>;

export function cellularAsyncStateKey(status: CellularAsyncStatus): TranslationKey {
  return CELLULAR_ASYNC_KEYS[status];
}

export function technicalErrorDetail(error: unknown): string | null {
  if (error instanceof Error) return error.message.trim() || null;
  if (typeof error === 'string') return error.trim() || null;
  return null;
}
