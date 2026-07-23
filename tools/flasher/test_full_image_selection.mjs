import test from 'node:test';
import assert from 'node:assert/strict';

import {
  beginFullImageSelection,
  commitFullImageSelection,
  createFullImageSelectionState,
  reconcileFullImageSelection,
} from './full-image-selection.mjs';

function deferred() {
  let resolve;
  const promise = new Promise((done) => { resolve = done; });
  return { promise, resolve };
}

async function selectWith(state, name, fetchPromise) {
  const request = beginFullImageSelection(state, name);
  const data = await fetchPromise;
  return commitFullImageSelection(state, request, name, data);
}

test('slower selection cannot overwrite a newer completed selection', async () => {
  const state = createFullImageSelectionState();
  const slowA = deferred();
  const fastB = deferred();

  const selectingA = selectWith(state, 'A-full.bin', slowA.promise);
  const selectingB = selectWith(state, 'B-full.bin', fastB.promise);
  fastB.resolve(new Uint8Array([2]));
  assert.equal(await selectingB, true);
  slowA.resolve(new Uint8Array([1]));
  assert.equal(await selectingA, false);

  assert.equal(state.selected, 'B-full.bin');
  assert.equal(state.file.name, 'B-full.bin');
  assert.deepEqual([...state.file.data], [2]);
});

test('clearing selection invalidates an in-flight fetch', async () => {
  const state = createFullImageSelectionState();
  const pending = deferred();
  const selecting = selectWith(state, 'A-full.bin', pending.promise);

  beginFullImageSelection(state, '');
  pending.resolve(new Uint8Array([1]));
  assert.equal(await selecting, false);
  assert.equal(state.selected, '');
  assert.equal(state.file, null);
});

test('refresh invalidates a selection no longer present as a full image', () => {
  const state = createFullImageSelectionState();
  const request = beginFullImageSelection(state, 'A-full.bin');
  commitFullImageSelection(state, request, 'A-full.bin', new Uint8Array([1]));

  assert.equal(reconcileFullImageSelection(state, [
    { name: 'A-full.bin', type: 'app' },
    { name: 'B-full.bin', type: 'full' },
  ]), true);
  assert.equal(state.selected, '');
  assert.equal(state.file, null);
});
