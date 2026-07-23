import { describe, expect, it } from 'vitest';

import appCss from './app.css?raw';

describe('无线参数样式', () => {
  it('射频提示色按 radio0 再 radio1 排列', () => {
    expect(appCss).toMatch(
      /\.radio-key\s*\{[^}]*linear-gradient\(90deg,\s*var\(--ok\)\s+0\s+50%,\s*var\(--accent\)\s+50%\)/s,
    );
  });
});
