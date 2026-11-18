import type { LogEntry, LogLevel } from '../../api/types';

export const LOG_LEVELS = ['DEBUG', 'INFO', 'WARN', 'ERR'] as const satisfies readonly LogLevel[];
const MAX_LOG_CHARACTERS = 1024 * 1024;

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
  // 浏览器同样按整条淘汰旧日志，避免连续大报文让页面占用无限增长。
  let start = merged.length;
  let characters = 0;
  while (start > 0 && merged.length - start < normalizedLimit) {
    const size = merged[start - 1]!.msg.length;
    if (start < merged.length && characters + size > MAX_LOG_CHARACTERS) break;
    characters += size;
    start--;
  }
  return merged.slice(start);
}

export function filterLogs(entries: readonly LogEntry[], filters: LogFilters): LogEntry[] {
  const query = filters.message.toLocaleLowerCase();
  return entries.filter((entry) =>
    (filters.level === 'all' || entry.level === filters.level)
    && (filters.tag === 'all' || entry.tag === filters.tag)
    && (!query || entry.msg.toLocaleLowerCase().includes(query)),
  );
}
