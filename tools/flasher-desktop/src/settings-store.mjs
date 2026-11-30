import fs from 'node:fs';
import path from 'node:path';

export const DEFAULT_SETTINGS = Object.freeze({
  firmwareDir: '',
  lastPortName: '',
  windowBounds: null,
});

function sanitizeBounds(raw) {
  if (!raw || typeof raw !== 'object') return null;
  const width = Number(raw.width);
  const height = Number(raw.height);
  if (!Number.isFinite(width) || !Number.isFinite(height)) return null;
  if (width < 640 || height < 480 || width > 7680 || height > 4320) return null;
  const out = { width: Math.round(width), height: Math.round(height) };
  if (Number.isFinite(Number(raw.x)) && Number.isFinite(Number(raw.y))) {
    out.x = Math.round(Number(raw.x));
    out.y = Math.round(Number(raw.y));
  }
  return out;
}

export function sanitizeSettings(raw) {
  const src = raw && typeof raw === 'object' ? raw : {};
  return {
    firmwareDir: typeof src.firmwareDir === 'string' ? src.firmwareDir.trim() : '',
    lastPortName: typeof src.lastPortName === 'string' ? src.lastPortName.trim().toUpperCase() : '',
    windowBounds: sanitizeBounds(src.windowBounds),
  };
}

export function createSettingsStore(filePath) {
  let state = { ...DEFAULT_SETTINGS };

  function load() {
    try {
      const raw = JSON.parse(fs.readFileSync(filePath, 'utf8'));
      state = sanitizeSettings(raw);
    } catch {
      state = { ...DEFAULT_SETTINGS };
    }
    return { ...state };
  }

  function save(patch) {
    state = sanitizeSettings({ ...state, ...(patch || {}) });
    fs.mkdirSync(path.dirname(filePath), { recursive: true });
    const tmp = `${filePath}.tmp`;
    fs.writeFileSync(tmp, JSON.stringify(state, null, 2), 'utf8');
    fs.renameSync(tmp, filePath);
    return { ...state };
  }

  function get() {
    return { ...state };
  }

  load();
  return { load, save, get };
}
