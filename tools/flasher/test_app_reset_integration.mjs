import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';

const appSource = await readFile(new URL('./app.js', import.meta.url), 'utf8');

test('identify uses a plain loader while doFlash uses the watchdog wrapper', () => {
  assert.match(
    appSource,
    /import\s+\{\s*createHardReset\s*,\s*createLoaderOptions\s*\}\s+from\s+['"]\.\/reset\.mjs['"];/,
  );

  const plainLoaderConstructions = appSource.match(
    /new\s+ESPLoader\s*\(\s*createLoaderOptions\s*\(\s*\{/g,
  ) ?? [];
  const watchdogLoaderConstructions = appSource.match(
    /createTpl5010Loader\s*\(\s*ESPLoader\s*,\s*createLoaderOptions\s*\(\s*\{/g,
  ) ?? [];

  assert.equal(plainLoaderConstructions.length, 1);
  assert.equal(watchdogLoaderConstructions.length, 1);

  assert.doesNotMatch(
    appSource,
    /try\s*\{\s*await\s+loader\.after\(\s*['"]hard_reset['"]\s*\)\s*;?\s*\}\s*catch\s*\([^)]*\)\s*\{\s*\}/s,
  );
});

test('hard reset completes before success is logged and GatewayID is written', () => {
  const doFlashStart = appSource.indexOf('async function doFlash(){');
  const doFlashEnd = appSource.indexOf(
    '// ---------- post-flash GatewayID via debug CLI ----------',
  );

  assert.notEqual(doFlashStart, -1, 'doFlash function must exist');
  assert.notEqual(doFlashEnd, -1, 'post-flash GatewayID section marker must exist');
  assert.ok(doFlashStart < doFlashEnd, 'doFlash must precede the post-flash section');

  const doFlashSource = appSource.slice(doFlashStart, doFlashEnd);
  const resetIndex = doFlashSource.indexOf("await loader.after('hard_reset')");
  const successIndex = doFlashSource.indexOf("logLine(t('msg_flash_done'),'ok')");
  const gatewayIdIndex = doFlashSource.indexOf('await writeGatewayIdAfterFlash()');

  assert.notEqual(resetIndex, -1, 'hard reset call must exist');
  assert.notEqual(successIndex, -1, 'flash success log must exist');
  assert.notEqual(gatewayIdIndex, -1, 'GatewayID write call must exist');
  assert.ok(resetIndex < successIndex, 'hard reset must happen before success is logged');
  assert.ok(successIndex < gatewayIdIndex, 'success must be logged before GatewayID writing');
});
