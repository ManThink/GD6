import type { LogEntry, LogLevel } from '../../api/types';

export const LOG_LEVELS = ['DEBUG', 'INFO', 'WARN', 'ERR'] as const satisfies readonly LogLevel[];

export interface LogFilters {
  level: LogLevel | 'all';
  tag: string | 'all';
  message: string;
}

export function formatLogTimestamp(milliseconds: number): string {
  const bootMilliseconds = Math.max(0, Math.trunc(milliseconds));
  const seconds = Math.floor(bootMilliseconds / 1_000);
  return `${seconds}.${String(bootMilliseconds % 1_000).padStart(3, '0')}`;
}

export function mergeLogEntries(
  current: readonly LogEntry[],
  incoming: readonly LogEntry[],
  limit = 500,
): LogEntry[] {
  const normalizedLimit = Number.isFinite(limit) ? Math.floor(limit) : 0;
  if (normalizedLimit <= 0) return [];

  const seen = new Set<number>();
  const merged: LogEntry[] = [];
  for (const item of [...current, ...incoming]) {
    if (seen.has(item.seq)) continue;
    seen.add(item.seq);
    merged.push(item);
  }
  merged.sort((left, right) => left.seq - right.seq);
  return merged.slice(-normalizedLimit);
}

export function filterLogs(entries: readonly LogEntry[], filters: LogFilters): LogEntry[] {
  const query = filters.message.toLocaleLowerCase();
  return entries.filter((entry) =>
    (filters.level === 'all' || entry.level === filters.level)
    && (filters.tag === 'all' || entry.tag === filters.tag)
    && (!query || entry.msg.toLocaleLowerCase().includes(query)),
  );
}
