import { describe, expect, it } from 'vitest';

import {
  FILE_UPLOAD_MAX_BYTES,
  buildUploadItems,
  normalizePrefix,
  validateUploadTarget,
} from './model';

function file(name: string, size = 1): File {
  return new File([new Uint8Array(size)], name);
}

describe('文件上传模型', () => {
  it('规范化前缀：去除前导斜杠和点段，并保证唯一尾斜杠', () => {
    expect(normalizePrefix('  ///web/./assets  ')).toBe('web/assets/');
    expect(normalizePrefix('/')).toBe('');
    expect(normalizePrefix('config')).toBe('config/');
  });

  it.each([
    ['', 'empty'],
    ['/web/app.js', 'invalid-path'],
    ['web/', 'invalid-path'],
    ['web//app.js', 'invalid-path'],
    ['web/./app.js', 'invalid-path'],
    ['web/../app.js', 'invalid-path'],
    ['web/a..b.js', 'invalid-path'],
    ['web/应用.js', 'invalid-character'],
    [`${'a'.repeat(27)}.bin`, 'path-too-long'],
  ] as const)('拒绝目标路径 %j', (target, error) => {
    expect(validateUploadTarget(target, 1)).toBe(error);
  });

  it('允许精确 30 字符与 1 MiB，并拒绝空文件和超过 1 MiB', () => {
    const target = `${'a'.repeat(26)}.bin`;
    expect(target).toHaveLength(30);
    expect(validateUploadTarget(target, FILE_UPLOAD_MAX_BYTES)).toBeNull();
    expect(validateUploadTarget(target, 0)).toBe('empty-file');
    expect(validateUploadTarget(target, FILE_UPLOAD_MAX_BYTES + 1)).toBe('file-too-large');
  });

  it('构建 ready 项并拒绝重复目标，不让 webkitRelativePath 逃逸', () => {
    const first = file('app.js');
    const duplicate = file('app.js');
    const escaped = file('safe.js');
    Object.defineProperty(escaped, 'webkitRelativePath', { value: '../safe.js' });

    const items = buildUploadItems([first, duplicate, escaped], '/web');

    expect(items.map(({ target, status, progress, error, errorKind }) => ({ target, status, progress, error, errorKind }))).toEqual([
      { target: 'web/app.js', status: 'ready', progress: 0, error: null, errorKind: null },
      { target: 'web/app.js', status: 'failed', progress: 0, error: 'duplicate-target', errorKind: 'validation' },
      { target: 'web/../safe.js', status: 'failed', progress: 0, error: 'invalid-path', errorKind: 'validation' },
    ]);
  });

  it('保留前缀中的空段，让目标校验明确拒绝而不是悄悄改写路径', () => {
    expect(normalizePrefix('web//assets')).toBe('web//assets/');
    expect(buildUploadItems([file('app.js')], 'web//assets')[0]?.error).toBe('invalid-path');
  });
});
