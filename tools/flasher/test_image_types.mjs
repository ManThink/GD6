import test from 'node:test';
import assert from 'node:assert/strict';
import { IMAGE_TYPES, TYPE_ABBR, guessImageType } from './image-types.mjs';

test('full image is classified before generic app image', () => {
  assert.equal(guessImageType('GD6-1.2.3-EU868-full.bin'), 'full');
  assert.equal(guessImageType('firmware.bin'), 'app');
  assert.ok(IMAGE_TYPES.includes('full'));
  assert.equal(TYPE_ABBR.full, 'FULL');
});

test('existing image classifications remain unchanged', () => {
  assert.equal(guessImageType('bootloader.bin'), 'bootloader');
  assert.equal(guessImageType('partition-table.bin'), 'partition');
  assert.equal(guessImageType('ota_data_initial.bin'), 'otadata');
  assert.equal(guessImageType('spiffs.bin'), 'fs');
});
