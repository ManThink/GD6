import { defineConfig } from '@playwright/test';

export function shouldReuseServer(value?: string): boolean {
  return value === '1';
}

export default defineConfig({
  testDir: './e2e',
  fullyParallel: false,
  workers: 1,
  timeout: 30_000,
  expect: { timeout: 8_000 },
  outputDir: 'test-results',
  reporter: 'list',
  use: {
    baseURL: 'http://127.0.0.1:4173',
    viewport: { width: 1440, height: 950 },
    screenshot: 'only-on-failure',
    trace: 'off',
  },
  webServer: {
    command: 'node node_modules/vite/bin/vite.js --host 127.0.0.1 --port 4173 --strictPort',
    url: 'http://127.0.0.1:4173',
    reuseExistingServer: shouldReuseServer(process.env.GD6_E2E_REUSE_SERVER),
    timeout: 120_000,
  },
});
