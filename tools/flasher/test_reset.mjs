import assert from 'node:assert/strict';
import test from 'node:test';

import {
  PlatformIOHardReset,
  createHardReset,
  createLoaderOptions,
} from './reset.mjs';

test('PlatformIO hard reset pulses RTS with the PlatformIO timing', async () => {
  const calls = [];
  const transport = {
    async setRTS(value) {
      calls.push(['rts', value]);
    },
  };
  const sleep = async (milliseconds) => {
    calls.push(['sleep', milliseconds]);
  };

  await new PlatformIOHardReset(transport, sleep).reset();

  assert.deepEqual(calls, [
    ['rts', true],
    ['sleep', 100],
    ['rts', false],
  ]);
});

test('PlatformIO hard reset propagates the initial RTS error by identity', async () => {
  const expectedError = new Error('setRTS failed');
  const transport = {
    async setRTS(value) {
      if (value === true) {
        throw expectedError;
      }
    },
  };

  await assert.rejects(
    new PlatformIOHardReset(transport, async () => {}).reset(),
    (actualError) => {
      assert.strictEqual(actualError, expectedError);
      return true;
    },
  );
});

test('PlatformIO hard reset propagates the release RTS error by identity', async () => {
  const expectedError = new Error('release setRTS failed');
  const transport = {
    async setRTS(value) {
      if (value === false) {
        throw expectedError;
      }
    },
  };

  await assert.rejects(
    new PlatformIOHardReset(transport, async () => {}).reset(),
    (actualError) => {
      assert.strictEqual(actualError, expectedError);
      return true;
    },
  );
});

test('loader options preserve inputs and expose the PlatformIO hard-reset factory', () => {
  const transport = { name: 'transport' };
  const baudrate = 460800;
  const terminal = { name: 'terminal' };

  const options = createLoaderOptions({ transport, baudrate, terminal });

  assert.strictEqual(options.transport, transport);
  assert.strictEqual(options.baudrate, baudrate);
  assert.strictEqual(options.terminal, terminal);
  assert.strictEqual(options.debugLogging, false);
  assert.strictEqual(options.resetConstructors.hardReset, createHardReset);
  assert.ok(options.resetConstructors.hardReset(transport) instanceof PlatformIOHardReset);
});
