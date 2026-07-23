import { describe, expect, it } from 'vitest';

import type { CellularRegistrationState, CellularSimState } from '../../api/types';
import { catalogs, LANGUAGES } from '../../i18n/catalog';
import {
  cellularAsyncStateKey,
  cellularRegistrationKey,
  cellularSimKey,
  cellularSummaryKey,
  dhcpModeKey,
  technicalErrorDetail,
} from './cellularPresentation';

describe('network status presentation', () => {
  it('maps every SIM and registration enum to localized copy in all catalogs', () => {
    const simStates = ['absent', 'pin_required', 'ready', 'error', 'unknown'] as const satisfies readonly CellularSimState[];
    const registrationStates = ['not_registered', 'searching', 'denied', 'home', 'roaming', 'unknown'] as const satisfies readonly CellularRegistrationState[];

    for (const language of LANGUAGES) {
      for (const state of simStates) {
        const copy = catalogs[language][cellularSimKey(state)];
        expect(copy.trim()).not.toBe('');
        expect(copy).not.toBe(state);
      }
      for (const state of registrationStates) {
        const copy = catalogs[language][cellularRegistrationKey(state)];
        expect(copy.trim()).not.toBe('');
        expect(copy).not.toBe(state);
      }
    }
  });

  it('distinguishes all optional DHCP values and extracts diagnostics', () => {
    expect(dhcpModeKey(true)).toBe('network.autoDhcp');
    expect(dhcpModeKey(false)).toBe('network.manualStatic');
    expect(dhcpModeKey(undefined)).toBe('common.unknown');
    expect(technicalErrorDetail(new Error('modem diagnostic'))).toBe('modem diagnostic');
  });

  it('derives the cellular summary in SIM, registration, then PPP order', () => {
    expect(cellularSummaryKey({ ...fixture, modem_present: false })).toBe('network.noModule');
    expect(cellularSummaryKey({ ...fixture, sim_state: 'pin_required' })).toBe('network.simPinRequired');
    expect(cellularSummaryKey({ ...fixture, reg_state: 'searching', ppp_connected: true })).toBe('network.regSearching');
    expect(cellularSummaryKey({ ...fixture, reg_state: 'home', ppp_connected: false })).toBe('network.registeredNotConnected');
    expect(cellularSummaryKey({ ...fixture, reg_state: 'roaming', ppp_connected: true })).toBeNull();
  });

  it('keeps loading, error, timeout, and empty states distinct', () => {
    expect(cellularAsyncStateKey('loading')).toBe('async.loading');
    expect(cellularAsyncStateKey('error')).toBe('network.cellularLoadFailed');
    expect(cellularAsyncStateKey('timeout')).toBe('async.timeout.message');
    expect(cellularAsyncStateKey('empty')).toBe('async.empty.message');
  });
});

const fixture = {
  modem_present: true,
  sim_state: 'ready',
  reg_state: 'home',
  ppp_connected: true,
} as const;
