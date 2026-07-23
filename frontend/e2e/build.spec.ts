import { execFileSync } from 'node:child_process';
import { readFileSync, readdirSync } from 'node:fs';
import { resolve } from 'node:path';

import { expect, test } from '@playwright/test';

test('部署目录严格为三文件且 HTML 使用裸 script/style 引用', () => {
  const web = resolve('..', 'data', 'web');
  execFileSync(process.execPath, ['scripts/check-build.mjs', web], { cwd: resolve('.'), stdio: 'pipe' });
  expect(readdirSync(web).sort()).toEqual(['app.js', 'index.html', 'style.css']);
  const html = readFileSync(resolve(web, 'index.html'), 'utf8');
  expect(html.match(/<script\b/g)).toHaveLength(1);
  expect(html.match(/<link\b[^>]*rel=["']stylesheet["']/g)).toHaveLength(1);
  expect(html).toMatch(/<script\b[^>]*src=["']\/app\.js["']/);
  expect(html).toMatch(/<link\b[^>]*href=["']\/style\.css["']/);
  expect(html).not.toMatch(/(?:src|href)=["']\.\//);
});
