import { expect, test } from '@playwright/test';

import { API_ROUTE_CONTRACT, installApiFixture } from './api-fixture';

test('fixture 穷举处理 43 个 method + path API 契约', async ({ page }) => {
  const fixture = await installApiFixture(page);
  expect(API_ROUTE_CONTRACT).toHaveLength(43);
  expect(new Set(API_ROUTE_CONTRACT.map(([method, path]) => `${method} ${path}`)).size).toBe(43);
  await page.goto('/api/status');
  fixture.calls.length = 0;

  const results = await page.evaluate(async (contracts) => Promise.all(contracts.map(async ([method, path]) => {
    const hasBody = method === 'POST' || method === 'PUT';
    const response = await fetch(path, {
      method,
      headers: hasBody ? { 'Content-Type': 'application/json' } : undefined,
      body: hasBody ? JSON.stringify({ password: 'wifi!0804', action: 'on', type: 'system' }) : undefined,
    });
    return { method, path, status: response.status };
  })), API_ROUTE_CONTRACT);

  expect(results.filter(({ status }) => status >= 400)).toEqual([]);
  expect(fixture.unhandled).toEqual([]);
  const byMethodAndPath = ([method, path]: readonly [string, string]) => `${method} ${path}`;
  expect(fixture.calls.map(({ method, path }) => [method, path] as const).sort((a, b) => byMethodAndPath(a).localeCompare(byMethodAndPath(b))))
    .toEqual([...API_ROUTE_CONTRACT].sort((a, b) => byMethodAndPath(a).localeCompare(byMethodAndPath(b))));
});

test('蜂窝配置忽略旧客户端的波特率字段并保留合法更新', async ({ page }) => {
  await installApiFixture(page);
  await page.goto('/api/status');

  const config = await page.evaluate(async () => {
    await fetch('/api/cellular', {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        enabled: false,
        apn: 'legacy-apn',
        username: 'legacy-user',
        password: 'new-password',
        pin: '1234',
        priority: 'primary',
        baudrate: 9600,
      }),
    });
    return fetch('/api/cellular').then((response) => response.json());
  });

  expect(config).toMatchObject({
    enabled: false,
    apn: 'legacy-apn',
    username: 'legacy-user',
    password_set: true,
    pin_set: true,
    priority: 'primary',
  });
  expect(config).not.toHaveProperty('baudrate');
  expect(config).not.toHaveProperty('password');
  expect(config).not.toHaveProperty('pin');
});
