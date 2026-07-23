import { expect, test } from '@playwright/test';

import config, { shouldReuseServer } from '../playwright.config';

test('Vite 服务默认独占严格端口，仅允许专用环境变量显式复用', () => {
  const server = Array.isArray(config.webServer) ? config.webServer[0] : config.webServer;
  expect(server?.command).toContain('--strictPort');
  expect(server?.reuseExistingServer).toBe(shouldReuseServer(process.env.GD6_E2E_REUSE_SERVER));
  expect(shouldReuseServer(undefined)).toBe(false);
  expect(shouldReuseServer('1')).toBe(true);
  expect(shouldReuseServer('true')).toBe(false);
});
