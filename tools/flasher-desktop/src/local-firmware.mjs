import fs from 'node:fs';
import fsp from 'node:fs/promises';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

export const ALLOWED_EXTENSIONS = Object.freeze(['.bin', '.img', '.app']);
export const MAX_FIRMWARE_BYTES = 32 * 1024 * 1024;
export const DEFAULT_IMAGE_TYPES = Object.freeze([
  'full',
  'app',
  'fs',
  'bootloader',
  'partition',
  'otadata',
]);

const DIR_TYPE_HINTS = Object.freeze({
  full: 'full',
  firmware: 'app',
  app: 'app',
  spiffs: 'fs',
  littlefs: 'fs',
  fs: 'fs',
  bootloader: 'bootloader',
  'partition-table': 'partition',
  partitions: 'partition',
  partition: 'partition',
  otadata: 'otadata',
});

export async function loadSharedImageTypes(flasherDir) {
  const modPath = path.join(flasherDir, 'image-types.mjs');
  return import(pathToFileURL(modPath).href);
}

function fallbackGuessImageType(name = '') {
  if (/-full\.bin$/i.test(name)) return 'full';
  if (/bootloader/i.test(name)) return 'bootloader';
  if (/partition/i.test(name)) return 'partition';
  if (/ota[-_ ]?data|otadata/i.test(name)) return 'otadata';
  if (/spiffs|littlefs|little_fs|fatfs|filesystem|\bfs\b|\bdata\b|sp3|\.fs\./i.test(name)) return 'fs';
  return 'app';
}

export function isAllowedExtension(filePath) {
  const ext = path.extname(String(filePath || '')).toLowerCase();
  return ALLOWED_EXTENSIONS.includes(ext);
}

export function classifyLocalImage({
  fileName,
  parentDirName = '',
  sidecarType = '',
  guessImageType = fallbackGuessImageType,
  validTypes = DEFAULT_IMAGE_TYPES,
}) {
  const trimmedSidecar = String(sidecarType || '').trim();
  if (trimmedSidecar && validTypes.includes(trimmedSidecar)) {
    return trimmedSidecar;
  }

  const guessed = guessImageType(fileName || '');
  if (guessed && guessed !== 'app') {
    return guessed;
  }

  const dirKey = String(parentDirName || '').trim().toLowerCase();
  if (dirKey && Object.prototype.hasOwnProperty.call(DIR_TYPE_HINTS, dirKey)) {
    return DIR_TYPE_HINTS[dirKey];
  }

  return guessed || 'app';
}

function extractSemver(name) {
  const m = String(name || '').match(/(?:^|[^0-9])(\d+)\.(\d+)\.(\d+)(?:[^0-9]|$)/);
  if (!m) return null;
  return [
    Number.parseInt(m[1], 10),
    Number.parseInt(m[2], 10),
    Number.parseInt(m[3], 10),
  ];
}

export function compareFirmwareEntries(a, b) {
  const va = extractSemver(a.name);
  const vb = extractSemver(b.name);
  if (va && vb) {
    for (let i = 0; i < 3; i += 1) {
      if (va[i] !== vb[i]) return vb[i] - va[i];
    }
  } else if (va && !vb) {
    return -1;
  } else if (!va && vb) {
    return 1;
  }
  return a.name.localeCompare(b.name, undefined, { numeric: true, sensitivity: 'base' });
}

async function readSidecarType(filePath) {
  try {
    return (await fsp.readFile(`${filePath}.type`, 'utf8')).trim();
  } catch {
    return '';
  }
}

export async function scanFirmwareDirectory(
  rootDir,
  {
    maxDepth = 2,
    guessImageType = fallbackGuessImageType,
    validTypes = DEFAULT_IMAGE_TYPES,
  } = {},
) {
  const resolvedRoot = await fsp.realpath(rootDir);
  const rootStat = await fsp.stat(resolvedRoot);
  if (!rootStat.isDirectory()) {
    throw new Error('Selected path is not a directory');
  }

  const discovered = [];

  async function walk(currentDir, depth) {
    let entries;
    try {
      entries = await fsp.readdir(currentDir, { withFileTypes: true });
    } catch {
      return;
    }

    for (const entry of entries) {
      if (entry.name.startsWith('.')) continue;
      const fullPath = path.join(currentDir, entry.name);
      if (entry.isDirectory()) {
        if (depth < maxDepth) {
          await walk(fullPath, depth + 1);
        }
        continue;
      }
      if (!entry.isFile()) continue;
      if (!isAllowedExtension(entry.name)) continue;

      let realFile;
      let st;
      try {
        realFile = await fsp.realpath(fullPath);
        if (!isPathInside(realFile, resolvedRoot)) continue;
        st = await fsp.stat(realFile);
      } catch {
        continue;
      }
      if (!st.isFile() || st.size > MAX_FIRMWARE_BYTES) continue;

      const relPath = path.relative(resolvedRoot, realFile).split(path.sep).join('/');
      const parentDirName = currentDir === resolvedRoot ? '' : path.basename(currentDir);
      const sidecarType = await readSidecarType(realFile);
      const type = classifyLocalImage({
        fileName: entry.name,
        parentDirName,
        sidecarType,
        guessImageType,
        validTypes,
      });

      discovered.push({
        baseName: entry.name,
        relPath,
        filePath: realFile,
        type,
        size: st.size,
        mtime: Math.trunc(st.mtimeMs),
      });
    }
  }

  await walk(resolvedRoot, 0);

  // Disambiguate duplicate basenames across subdirectories using relPath
  const nameCounts = new Map();
  for (const item of discovered) {
    nameCounts.set(item.baseName, (nameCounts.get(item.baseName) || 0) + 1);
  }

  const counts = Object.fromEntries(validTypes.map((t) => [t, 0]));
  const files = discovered
    .map((item) => {
      const name = nameCounts.get(item.baseName) > 1 ? item.relPath : item.baseName;
      counts[item.type] = (counts[item.type] || 0) + 1;
      return {
        name,
        relPath: item.relPath,
        filePath: item.filePath,
        type: item.type,
        size: item.size,
        mtime: item.mtime,
      };
    })
    .sort(compareFirmwareEntries);

  return {
    dir: resolvedRoot,
    files,
    counts,
  };
}

export function isPathInside(candidatePath, rootDir) {
  if (!candidatePath || !rootDir) return false;
  const resolvedCandidate = path.resolve(candidatePath);
  const resolvedRoot = path.resolve(rootDir);
  const rel = path.relative(
    process.platform === 'win32' ? resolvedRoot.toLowerCase() : resolvedRoot,
    process.platform === 'win32' ? resolvedCandidate.toLowerCase() : resolvedCandidate,
  );
  return rel !== '' && !rel.startsWith('..') && !path.isAbsolute(rel);
}

function normalizeKey(p) {
  const resolved = path.resolve(p);
  return process.platform === 'win32' ? resolved.toLowerCase() : resolved;
}

export function createFirmwareAccessGuard({
  guessImageType = fallbackGuessImageType,
  validTypes = DEFAULT_IMAGE_TYPES,
} = {}) {
  let allowedRootDir = null;
  const explicitFiles = new Set();

  return {
    async setRootDir(dirPath) {
      if (!dirPath) {
        allowedRootDir = null;
        return null;
      }
      const realDir = await fsp.realpath(dirPath);
      const st = await fsp.stat(realDir);
      if (!st.isDirectory()) {
        throw new Error('Selected path is not a directory');
      }
      allowedRootDir = realDir;
      return realDir;
    },

    getRootDir() {
      return allowedRootDir;
    },

    async allowExplicitFile(filePath, { forcedType = '' } = {}) {
      if (!filePath || typeof filePath !== 'string') {
        throw new Error('Invalid file path');
      }
      const realFile = await fsp.realpath(filePath);
      if (!isAllowedExtension(realFile)) {
        throw new Error(`Unsupported file extension: ${path.basename(realFile)}`);
      }
      const st = await fsp.stat(realFile);
      if (!st.isFile()) {
        throw new Error('Selected path is not a file');
      }
      if (st.size > MAX_FIRMWARE_BYTES) {
        throw new Error(`File exceeds maximum allowed size (${MAX_FIRMWARE_BYTES} bytes)`);
      }

      explicitFiles.add(normalizeKey(realFile));
      const baseName = path.basename(realFile);
      const sidecarType = await readSidecarType(realFile);
      const type = forcedType && validTypes.includes(forcedType)
        ? forcedType
        : classifyLocalImage({
            fileName: baseName,
            parentDirName: path.basename(path.dirname(realFile)),
            sidecarType,
            guessImageType,
            validTypes,
          });

      return {
        name: baseName,
        relPath: baseName,
        filePath: realFile,
        type,
        size: st.size,
        mtime: Math.trunc(st.mtimeMs),
        direct: true,
      };
    },

    isAllowedPath(realFilePath) {
      if (!realFilePath) return false;
      if (explicitFiles.has(normalizeKey(realFilePath))) return true;
      if (allowedRootDir && isPathInside(realFilePath, allowedRootDir)) return true;
      return false;
    },

    async readAllowedFile(filePath) {
      if (!filePath || typeof filePath !== 'string') {
        throw new Error('Invalid file path');
      }
      let realFile;
      try {
        realFile = await fsp.realpath(filePath);
      } catch {
        throw new Error('Firmware file does not exist');
      }
      if (!this.isAllowedPath(realFile)) {
        throw new Error('Access denied: firmware file is outside authorized paths');
      }
      if (!isAllowedExtension(realFile)) {
        throw new Error('Access denied: unsupported file extension');
      }
      const st = await fsp.stat(realFile);
      if (!st.isFile()) {
        throw new Error('Target path is not a file');
      }
      if (st.size > MAX_FIRMWARE_BYTES) {
        throw new Error('Firmware file exceeds maximum allowed size');
      }
      const buf = await fsp.readFile(realFile);
      return new Uint8Array(buf.buffer, buf.byteOffset, buf.byteLength);
    },

    async scanRoot(dirPath) {
      const target = dirPath ? await this.setRootDir(dirPath) : allowedRootDir;
      if (!target) {
        return { dir: '', files: [], counts: Object.fromEntries(validTypes.map((t) => [t, 0])) };
      }
      return scanFirmwareDirectory(target, { guessImageType, validTypes });
    },

    hasExistingFile(filePath) {
      try {
        return Boolean(filePath && fs.statSync(filePath).isFile());
      } catch {
        return false;
      }
    },
  };
}
