import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, mkdir, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { checkBuild } from './check-build.mjs';

async function fixture(files) {
  const root = await mkdtemp(join(tmpdir(), 'gd6-web-'));
  await mkdir(root, { recursive: true });
  await Promise.all(Object.entries(files).map(([name, body]) => writeFile(join(root, name), body)));
  return root;
}

test('accepts the exact three deployable files with bare asset URLs', async () => {
  const root = await fixture({
    'index.html': '<link rel="stylesheet" href="/style.css"><script src="/app.js"></script>',
    'app.js': 'console.log("ok")',
    'style.css': ':root{}',
  });
  await assert.doesNotReject(checkBuild(root));
});

test('rejects extra files, query strings, and files above 1 MiB', async () => {
  const extra = await fixture({ 'index.html': '/app.js', 'app.js': '', 'style.css': '', 'logo.png': '' });
  await assert.rejects(checkBuild(extra), /exactly index.html, app.js, style.css/);
  const query = await fixture({ 'index.html': '/app.js?v=1 /style.css', 'app.js': '', 'style.css': '' });
  await assert.rejects(checkBuild(query), /query string/);
  const huge = await fixture({ 'index.html': '/app.js /style.css', 'app.js': 'x'.repeat(1_048_577), 'style.css': '' });
  await assert.rejects(checkBuild(huge), /1 MiB/);
});

test('rejects asset URLs under nested paths', async () => {
  const root = await fixture({
    'index.html': '<link rel="stylesheet" href="/assets/style.css"><script src="/assets/app.js"></script>',
    'app.js': '',
    'style.css': '',
  });
  await assert.rejects(checkBuild(root), /exact bare asset URLs/);
});

test('rejects absolute CDN asset URLs', async () => {
  const root = await fixture({
    'index.html': '<link rel="stylesheet" href="https://cdn/style.css"><script src="https://cdn/app.js"></script>',
    'app.js': '',
    'style.css': '',
  });
  await assert.rejects(checkBuild(root), /exact bare asset URLs/);
});

test('rejects asset URLs with fragments', async () => {
  const root = await fixture({
    'index.html': '<link rel="stylesheet" href="/style.css#fragment"><script src="/app.js#fragment"></script>',
    'app.js': '',
    'style.css': '',
  });
  await assert.rejects(checkBuild(root), /exact bare asset URLs/);
});

test('rejects data attributes masquerading as deployable asset attributes', async () => {
  const root = await fixture({
    'index.html': '<link rel="stylesheet" data-href="/style.css"><script data-src="/app.js"></script>',
    'app.js': '',
    'style.css': '',
  });
  await assert.rejects(checkBuild(root), /exact bare asset URLs/);
});
