import { describe, expect, it } from 'vitest';

// @ts-expect-error 该静态审计只在 Vitest 的 Node 运行时读取源码，生产代码不依赖 Node 类型。
import { readFileSync } from 'node:fs';
import { catalogs, LANGUAGES } from '../../i18n/catalog';
import { isContiguousMask, isIPv4, recommendedSsid, sameSubnet } from './validation';

describe('网络参数校验', () => {
  it.each([
    ['0.0.0.0', true],
    ['192.168.1.210', true],
    ['255.255.255.255', true],
    ['256.1.1.1', false],
    ['192.168.1', false],
    ['192.168.1.1.5', false],
    ['192.168.-1.1', false],
    [' 192.168.1.1', false],
    ['gateway.local', false],
  ])('isIPv4(%s) 返回 %s', (value, expected) => {
    expect(isIPv4(value)).toBe(expected);
  });

  it.each([
    ['255.255.255.255', true],
    ['255.255.255.0', true],
    ['255.255.252.0', true],
    ['128.0.0.0', true],
    ['0.0.0.0', false],
    ['255.0.255.0', false],
    ['255.254.255.0', false],
    ['255.255.255.1', false],
    ['not-a-mask', false],
  ])('isContiguousMask(%s) 返回 %s', (value, expected) => {
    expect(isContiguousMask(value)).toBe(expected);
  });

  it.each([
    ['192.168.1.50', '192.168.1.1', '255.255.255.0', true],
    ['10.2.5.4', '10.2.7.1', '255.255.252.0', true],
    ['192.168.1.50', '192.168.2.1', '255.255.255.0', false],
    ['10.2.5.4', '10.2.8.1', '255.255.252.0', false],
    ['bad', '10.2.8.1', '255.255.252.0', false],
  ])('sameSubnet(%s, %s, %s) 返回 %s', (ip, gateway, mask, expected) => {
    expect(sameSubnet(ip, gateway, mask)).toBe(expected);
  });

  it('按网关 EUI 生成唯一推荐 SSID', () => {
    expect(recommendedSsid('5a53012a00000288')).toBe('GD6-5A53012A00000288');
    expect(recommendedSsid('')).toBe('');
  });

  it('日语和西班牙语显式声明全部 137 个任务 5 键，禁止展开 English 回退', () => {
    const task5Keys = Object.keys(catalogs.zh).filter((key) => /^(ethernet|wifi|cellular)\./.test(key));
    expect(task5Keys).toHaveLength(137);
    for (const language of LANGUAGES) {
      expect(task5Keys.every((key) => catalogs[language][key as keyof typeof catalogs.zh])).toBe(true);
    }

    const source = readFileSync('src/i18n/catalog.ts', 'utf8');
    const japanese = source.match(/const task5Ja = \{([\s\S]*?)\n\} as const satisfies/);
    const spanish = source.match(/const task5Es = \{([\s\S]*?)\n\} as const satisfies/);
    expect(japanese?.[1]).not.toContain('...task5En');
    expect(spanish?.[1]).not.toContain('...task5En');
  });
});
