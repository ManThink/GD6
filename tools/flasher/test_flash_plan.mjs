import test from 'node:test';
import assert from 'node:assert/strict';
import { createFlashPlan, FLASH_MODES, FULL_IMAGE_SIZE } from './flash-plan.mjs';

const bytes = (size) => new Uint8Array(size);

test('exports stable flash mode names', () => {
  assert.deepEqual(FLASH_MODES, { FULL: 'full', PARTITION: 'partition' });
  assert.equal(Object.isFrozen(FLASH_MODES), true);
});

test('full mode creates one address-zero entry and forces erase and 8MB', () => {
  const data = bytes(FULL_IMAGE_SIZE);
  const file = { name: 'GD6-1.0.0-EU868-full.bin', size: data.byteLength, data };
  const plan = createFlashPlan({ mode: 'full', fullFile: file });

  assert.equal(plan.entries.length, 1);
  assert.equal(plan.entries[0].address, 0);
  assert.equal(plan.entries[0].addrStr, '0x0');
  assert.equal(plan.entries[0].data, data);
  assert.equal(plan.eraseAll, true);
  assert.equal(plan.flashSize, '8MB');
});

test('full mode requires an exactly 8MiB image', () => {
  assert.throws(
    () => createFlashPlan({ mode: 'full', fullFile: null }),
    /complete image|full image/i,
  );
  assert.throws(
    () => createFlashPlan({
      mode: 'full',
      fullFile: {
        name: 'bad-declared-size.bin',
        size: FULL_IMAGE_SIZE - 1,
        data: bytes(FULL_IMAGE_SIZE),
      },
    }),
    /8MiB/i,
  );
  assert.throws(
    () => createFlashPlan({
      mode: 'full',
      fullFile: {
        name: 'bad-data-size.bin',
        size: FULL_IMAGE_SIZE,
        data: bytes(FULL_IMAGE_SIZE - 1),
      },
    }),
    /8MiB/i,
  );
});

test('partition mode preserves enabled files, erase choice, and flash size', () => {
  const data = bytes(3);
  const plan = createFlashPlan({
    mode: 'partition',
    eraseRequested: true,
    flashSize: '4MB',
    partitions: [
      {
        id: 'app',
        name: 'Application',
        on: true,
        address: 0x20000,
        addrStr: '0x20000',
        file: { name: 'app.bin', size: data.byteLength, data },
      },
      {
        id: 'fs',
        name: 'Filesystem',
        on: false,
        address: 0x5A0000,
        addrStr: '0x5A0000',
        file: { name: 'fs.bin', size: 4, data: bytes(4) },
      },
    ],
  });

  assert.equal(plan.entries.length, 1);
  assert.equal(plan.entries[0].address, 0x20000);
  assert.equal(plan.entries[0].data, data);
  assert.equal(plan.eraseAll, true);
  assert.equal(plan.flashSize, '4MB');
});

test('partition mode rejects empty selection and invalid addresses', () => {
  assert.throws(
    () => createFlashPlan({ mode: 'partition', partitions: [] }),
    /partition/i,
  );
  assert.throws(
    () => createFlashPlan({
      mode: 'partition',
      partitions: [
        {
          id: 'app',
          name: 'Application',
          on: true,
          address: Number.NaN,
          addrStr: 'bad',
          file: { name: 'app.bin', size: 1, data: bytes(1) },
        },
      ],
    }),
    /bad|offset/i,
  );
});

test('rejects unknown flash modes', () => {
  assert.throws(() => createFlashPlan({ mode: 'mystery' }), /unknown flash mode/i);
});
