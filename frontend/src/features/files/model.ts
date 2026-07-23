export const FILE_UPLOAD_MAX_BYTES = 1024 * 1024;
export const FILE_TARGET_MAX_LENGTH = 30;

export type UploadTargetError =
  | 'empty'
  | 'empty-file'
  | 'file-too-large'
  | 'path-too-long'
  | 'invalid-path'
  | 'invalid-character'
  | 'duplicate-target';

export type UploadItemStatus = 'ready' | 'uploading' | 'done' | 'failed';
export type UploadItemErrorKind = 'validation' | 'runtime' | null;

export interface UploadItem {
  id: string;
  file: File;
  target: string;
  error: UploadTargetError | string | null;
  errorKind: UploadItemErrorKind;
  status: UploadItemStatus;
  progress: number;
}

export function normalizePrefix(prefix: string): string {
  const normalized = prefix
    .trim()
    .replace(/^\/+/, '')
    .replace(/(^|\/)\.\//g, '$1');
  return normalized && !normalized.endsWith('/') ? `${normalized}/` : normalized;
}

export function validateUploadTarget(target: string, size: number): UploadTargetError | null {
  if (size <= 0) return 'empty-file';
  if (size > FILE_UPLOAD_MAX_BYTES) return 'file-too-large';
  if (target.length === 0) return 'empty';
  if (target.length > FILE_TARGET_MAX_LENGTH) return 'path-too-long';
  if (
    target.startsWith('/')
    || target.endsWith('/')
    || target.includes('//')
    || target.includes('..')
    || target.split('/').some((segment) => segment === '' || segment === '.')
  ) return 'invalid-path';
  if (!/^[A-Za-z0-9._/-]+$/.test(target)) return 'invalid-character';
  return null;
}

export function buildUploadItems(files: Iterable<File>, prefix: string): UploadItem[] {
  const normalized = normalizePrefix(prefix);
  const seen = new Set<string>();
  return Array.from(files, (file, index) => {
    const relativePath = file.webkitRelativePath || file.name;
    const target = `${normalized}${relativePath}`;
    let error: UploadTargetError | null = validateUploadTarget(target, file.size);
    if (!error && seen.has(target)) error = 'duplicate-target';
    if (!error) seen.add(target);
    return {
      id: `${index}:${file.name}:${file.size}:${file.lastModified}`,
      file,
      target,
      error,
      errorKind: error ? 'validation' : null,
      status: error ? 'failed' : 'ready',
      progress: 0,
    };
  });
}
