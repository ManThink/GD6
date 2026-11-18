import type { LogEntry } from '../../api/types';
import { describe, expect, it } from 'vitest';
import { filterLogs, formatLogTimestamp, mergeLogEntries } from './model';

const ENTRIES: LogEntry[] = [
  { seq: 1, ts_ms: 8_465_123, level: 'INFO', tag: 'web', msg: 'Gateway Started' },
  { seq: 2, ts_ms: 8_465_456, level: 'WARN', tag: 'websocket', msg: 'gateway retry' },
  { seq: 3, ts_ms: 8_465_789, level: 'INFO', tag: 'pkt_fwd', msg: 'RXPK forwarded' },
];

describe('日志模型', () => {
  it('将启动毫秒格式化为秒.毫秒且不转换为墙钟时间', () => {
    expect(formatLogTimestamp(8_465_123)).toBe('8465.123');
  });

  it('按 seq 稳定去重后升序排列，并保留首次选中的值且不修改输入', () => {
    const current = [ENTRIES[2]!, ENTRIES[0]!];
    const duplicate = { ...ENTRIES[0]!, msg: '不应覆盖已显示内容' };
    const next: LogEntry = { seq: 4, ts_ms: 8_466_000, level: 'ERR', tag: 'mqtt_bridge', msg: 'offline' };
    const incoming = [next, ENTRIES[1]!, duplicate];
    const currentSnapshot = [...current];
    const incomingSnapshot = [...incoming];

    expect(mergeLogEntries(current, incoming)).toEqual([
      ENTRIES[0],
      ENTRIES[1],
      ENTRIES[2],
      next,
    ]);
    expect(current).toEqual(currentSnapshot);
    expect(incoming).toEqual(incomingSnapshot);
  });

  it('只保留最新的前端环形窗口，同时维持稳定顺序', () => {
    expect(mergeLogEntries(ENTRIES, [], 2)).toEqual(ENTRIES.slice(1));
  });

  it('大日志按整条淘汰，单条完整 JSON 不被字符预算截断', () => {
    const msg = `JSON up: ${JSON.stringify({ data: 'A'.repeat(600_000), tail: '完整结束' })}`;
    const first = { ...ENTRIES[0]!, msg };
    const second = { ...ENTRIES[1]!, msg };
    expect(mergeLogEntries([first], [second])).toEqual([second]);
    const oversized = { ...first, msg: 'A'.repeat(1_100_000) };
    expect(mergeLogEntries([], [oversized])).toEqual([oversized]);
  });

  it('非正数、NaN 和小于 1 的 limit 返回空数组，非整数 limit 向下取整', () => {
    expect(mergeLogEntries(ENTRIES, [], 0)).toEqual([]);
    expect(mergeLogEntries(ENTRIES, [], -1)).toEqual([]);
    expect(mergeLogEntries(ENTRIES, [], Number.NaN)).toEqual([]);
    expect(mergeLogEntries(ENTRIES, [], 0.9)).toEqual([]);
    expect(mergeLogEntries(ENTRIES, [], 2.9)).toEqual(ENTRIES.slice(1));
  });

  it('按精确 level、精确 tag 和不区分大小写的消息过滤', () => {
    expect(filterLogs(ENTRIES, { level: 'INFO', tag: 'web', message: 'gateway' })).toEqual([
      ENTRIES[0],
    ]);
    expect(filterLogs(ENTRIES, { level: 'WARN', tag: 'web', message: '' })).toEqual([]);
    expect(filterLogs(ENTRIES, { level: 'all', tag: 'pkt_fwd', message: 'rxpk' })).toEqual([
      ENTRIES[2],
    ]);
  });
});
