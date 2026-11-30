import assert from 'node:assert/strict';
import fsp from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';
import {
  IMAGE_TYPES as SHARED_IMAGE_TYPES,
  guessImageType as sharedGuessImageType,
} from '../../flasher/image-types.mjs';
import {
  classifyLocalImage,
  compareFirmwareEntries,
  createFirmwareAccessGuard,
  loadSharedImageTypes,
  scanFirmwareDirectory,
} from '../src/local-firmware.mjs';

async function withTempDir(fn) {
  const dir = await fsp.mkdtemp(path.join(os.tmpdir(), 'gd6-flasher-desktop-test-'));
  try {
    return await fn(dir);
  } finally {
    await fsp.rm(dir, { recursive: true, force: true });
  }
}

test('loadSharedImageTypes loads tools/flasher/image-types.mjs directly', async () => {
  const flasherDir = path.resolve(import.meta.dirname, '..', '..', 'flasher');
  const mod = await loadSharedImageTypes(flasherDir);
  assert.deepEqual(mod.IMAGE_TYPES, SHARED_IMAGE_TYPES);
  assert.equal(mod.guessImageType('GD6-1.1.5-EU868-full.bin'), 'full');
});

test('classifyLocalImage respects sidecar > filename > parent directory hint', () => {
  assert.equal(
    classifyLocalImage({
      fileName: 'custom.bin',
      parentDirName: 'firmware',
      sidecarType: 'full',
      guessImageType: sharedGuessImageType,
    }),
    'full',
  );
  assert.equal(
    classifyLocalImage({
      fileName: 'GD6-1.1.5-US915-full.bin',
      parentDirName: 'firmware',
      guessImageType: sharedGuessImageType,
    }),
    'full',
  );
  assert.equal(
    classifyLocalImage({
      fileName: 'generic_image.bin',
      parentDirName: 'spiffs',
      guessImageType: sharedGuessImageType,
    }),
    'fs',
  );
  assert.equal(
    classifyLocalImage({
      fileName: 'generic_image.bin',
      parentDirName: 'partition-table',
      guessImageType: sharedGuessImageType,
    }),
    'partition',
  );
});

test('scanFirmwareDirectory classifies dist/ hierarchy, sorts latest version first, and ignores non-bin', async () => {
  await withTempDir(async (root) => {
    const files = [
      ['full/GD6-1.0.4-US915-full.bin', Buffer.alloc(64, 1)],
      ['full/GD6-1.1.5-US915-full.bin', Buffer.alloc(64, 2)],
      ['full/GD6-1.1.5-AS923-full.bin', Buffer.alloc(64, 3)],
      ['firmware/GD6-1.1.5-EU868-firmware.bin', Buffer.alloc(32, 4)],
      ['spiffs/GD6-1.1.5-EU868-spiffs.bin', Buffer.alloc(32, 5)],
      ['bootloader/GD6-1.1.5-EU868-bootloader.bin', Buffer.alloc(16, 6)],
      ['partition-table/GD6-1.1.5-EU868-partitions.bin', Buffer.alloc(16, 7)],
      ['otadata/GD6-1.1.5-EU868-otadata.bin', Buffer.alloc(16, 8)],
      ['build_info/GD6-1.1.5-EU868.json', Buffer.from('{}')],
      ['a/b/c/too-deep-firmware.bin', Buffer.alloc(16, 9)],
    ];
    for (const [rel, data] of files) {
      const full = path.join(root, rel);
      await fsp.mkdir(path.dirname(full), { recursive: true });
      await fsp.writeFile(full, data);
    }

    const res = await scanFirmwareDirectory(root, {
      guessImageType: sharedGuessImageType,
      validTypes: SHARED_IMAGE_TYPES,
    });

    assert.equal(res.files.length, 8);
    assert.deepEqual(res.counts, {
      full: 3,
      app: 1,
      fs: 1,
      bootloader: 1,
      partition: 1,
      otadata: 1,
    });

    const fullNames = res.files.filter((f) => f.type === 'full').map((f) => f.name);
    assert.deepEqual(fullNames, [
      'GD6-1.1.5-AS923-full.bin',
      'GD6-1.1.5-US915-full.bin',
      'GD6-1.0.4-US915-full.bin',
    ]);
  });
});

test('scanFirmwareDirectory disambiguates duplicate basenames with relative path', async () => {
  await withTempDir(async (root) => {
    await fsp.mkdir(path.join(root, 'v1'), { recursive: true });
    await fsp.mkdir(path.join(root, 'v2'), { recursive: true });
    await fsp.writeFile(path.join(root, 'v1', 'firmware.bin'), Buffer.from([1, 2]));
    await fsp.writeFile(path.join(root, 'v2', 'firmware.bin'), Buffer.from([3, 4]));

    const res = await scanFirmwareDirectory(root, { guessImageType: sharedGuessImageType });
    assert.deepEqual(res.files.map((f) => f.name), ['v1/firmware.bin', 'v2/firmware.bin']);
  });
});

test('createFirmwareAccessGuard enforces directory boundary, explicit allowlist, and extension checks', async () => {
  await withTempDir(async (outer) => {
    const allowedDir = path.join(outer, 'dist');
    const outsideDir = path.join(outer, 'secret');
    await fsp.mkdir(allowedDir, { recursive: true });
    await fsp.mkdir(outsideDir, { recursive: true });

    const insideBin = path.join(allowedDir, 'firmware.bin');
    const outsideBin = path.join(outsideDir, 'other.bin');
    const outsideTxt = path.join(outsideDir, 'secret.txt');
    await fsp.writeFile(insideBin, Buffer.from([0xaa, 0xbb]));
    await fsp.writeFile(outsideBin, Buffer.from([0xcc, 0xdd]));
    await fsp.writeFile(outsideTxt, Buffer.from('nope'));

    const guard = createFirmwareAccessGuard({ guessImageType: sharedGuessImageType });
    await guard.setRootDir(allowedDir);

    // Allowed inside root dir
    const data1 = await guard.readAllowedFile(insideBin);
    assert.deepEqual([...data1], [0xaa, 0xbb]);

    // Blocked outside root dir
    await assert.rejects(() => guard.readAllowedFile(outsideBin), /outside authorized paths/i);

    // Explicitly allowed file works
    const meta = await guard.allowExplicitFile(outsideBin, { forcedType: 'full' });
    assert.equal(meta.type, 'full');
    assert.equal(meta.direct, true);
    const data2 = await guard.readAllowedFile(outsideBin);
    assert.deepEqual([...data2], [0xcc, 0xdd]);

    // Unsupported extension rejected even on explicit allow
    await assert.rejects(() => guard.allowExplicitFile(outsideTxt), /Unsupported file extension/i);
  });
});

test('compareFirmwareEntries places semver entries descending before unversioned entries', () => {
  const list = [
    { name: 'firmware.bin' },
    { name: 'GD6-1.0.9-EU868-full.bin' },
    { name: 'GD6-1.1.5-US915-full.bin' },
    { name: 'GD6-1.1.5-EU868-full.bin' },
  ].sort(compareFirmwareEntries);

  assert.deepEqual(list.map((x) => x.name), [
    'GD6-1.1.5-EU868-full.bin',
    'GD6-1.1.5-US915-full.bin',
    'GD6-1.0.9-EU868-full.bin',
    'firmware.bin',
  ]);
});
