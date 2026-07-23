import test from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';

const app = await readFile(new URL('./app.js', import.meta.url), 'utf8');
const html = await readFile(new URL('./index.html', import.meta.url), 'utf8');

test('full mode is the default and both mode controls exist', () => {
  assert.match(app, /let flashMode\s*=\s*FLASH_MODES\.FULL/);
  assert.match(html, /id="mode-full"[^>]*checked/);
  assert.match(html, /id="mode-partition"/);
  assert.match(html, /id="full-image-select"/);
  assert.match(html, /id="partition-flash-panel"/);
});

test('app filters full images and executes a tested flash plan', () => {
  assert.match(app, /\.filter\([^)]*type\s*===\s*['"]full['"]/);
  assert.match(app, /createFlashPlan\(\{/);
  assert.match(app, /if\(plan\.eraseAll\)/);
  assert.match(app, /flashSize:\s*plan\.flashSize/);
});

test('app delegates full-image races and refresh invalidation to the state helper', () => {
  assert.match(app, /commitFullImageSelection\(fullState,request,name,data\)/);
  assert.match(app, /reconcileFullImageSelection\(fullState,filesCache\)/);
});
