import { expect, test, type Page } from '@playwright/test';
import { readFile } from 'node:fs/promises';

import { installApiFixture, type ApiFixtureState } from './api-fixture';

const routes = [
  ['overview', '概览', '.overview-page .wc-quick'], ['lns', 'LoRaWAN NS', '#lns-vendor'],
  ['radio', '无线参数', '#radio-plan'], ['netstatus', '网络状态', '.interface-card'],
  ['ethernet', '有线网口 Ethernet', '.network-config-page .wc-seg'], ['wifi', 'Wi-Fi', '[role="group"][aria-label="模式"]'],
  ['cellular', '蜂窝 Cellular', '[data-testid="cellular-primary-row"]'], ['wireguard', 'WireGuard VPN', '#wg-endpoint'], ['ntp', '时间同步', '#ntp-server-0'],
  ['logs', '系统日志', '[role="log"]'],
  ['firmware', '固件升级', '[data-testid="upload-input"]'], ['files', '文件系统', '#files-prefix'],
  ['users', '用户安全', '#users-current'], ['remote', '远程配置', '#remote-broker'],
] as const;

type TestPage = Page & { errors?: string[]; fixture?: ApiFixtureState };

async function login(page: Page) {
  await page.goto('/');
  await expect(page.getByRole('heading', { level: 2, name: 'gwTool' })).toBeVisible();
  await page.getByLabel('访问密码').fill('wifi!0804');
  await page.getByRole('button', { name: '登录' }).click();
  await expect(page.getByRole('navigation', { name: '主导航' })).toBeVisible();
}

async function capture(page: Page, path: string) {
  await page.screenshot({ path, fullPage: true, animations: 'disabled' });
}

test.beforeEach(async ({ page }) => {
  const errors: string[] = [];
  page.on('console', (message) => { if (message.type() === 'error') errors.push(message.text()); });
  page.on('pageerror', (error) => errors.push(error.message));
  page.on('response', (response) => {
    if (response.status() >= 400) errors.push(`${response.status()} ${new URL(response.url()).pathname}`);
  });
  (page as TestPage).fixture = await installApiFixture(page);
  (page as TestPage).errors = errors;
});

test.afterEach(async ({ page }) => {
  expect((page as TestPage).errors ?? []).toEqual([]);
});

test('登录页桌面等宽并在窄屏单列显示完整品牌与表单', async ({ page }, testInfo) => {
  await page.goto('/');
  const brand = page.locator('.thinklink-brand');
  const logo = page.getByRole('img', { name: 'ThinkLink' });
  await expect(logo).toBeVisible();
  await expect(brand).toHaveCSS('background-color', 'rgba(0, 0, 0, 0)');
  await expect(brand).toHaveCSS('border-top-style', 'none');
  await expect(brand).toHaveCSS('padding', '0px');
  const promo = page.locator('.gd-login-promo');
  const form = page.locator('.gd-login-form');
  const content = page.locator('.login-form-content');
  const password = page.getByLabel('访问密码');
  const submit = page.getByRole('button', { name: '登录' });
  await expect(page.getByRole('heading', { level: 2, name: 'gwTool' })).toBeVisible();
  await expect(content).toBeVisible();
  expect(await content.evaluate((element) => {
    const style = getComputedStyle(element);
    return { display: style.display, flexDirection: style.flexDirection, gap: style.gap };
  })).toEqual({ display: 'flex', flexDirection: 'column', gap: '6px' });
  const desktopPromo = await promo.boundingBox();
  const desktopForm = await form.boundingBox();
  const desktopContent = await content.boundingBox();
  const desktopPassword = await password.boundingBox();
  const desktopSubmit = await submit.boundingBox();
  expect(desktopPromo).not.toBeNull();
  expect(desktopForm).not.toBeNull();
  expect(desktopContent).not.toBeNull();
  expect(desktopPassword).not.toBeNull();
  expect(desktopSubmit).not.toBeNull();
  expect(Math.abs(desktopPromo!.width - desktopForm!.width)).toBeLessThanOrEqual(1);
  expect(desktopContent!.width).toBeLessThanOrEqual(420.5);
  expect(Math.abs((desktopContent!.x + desktopContent!.width / 2) - (desktopForm!.x + desktopForm!.width / 2))).toBeLessThanOrEqual(1);
  expect(Math.abs((desktopContent!.y + desktopContent!.height / 2) - (desktopForm!.y + desktopForm!.height / 2))).toBeLessThanOrEqual(1);
  await expect(form).toHaveCSS('display', 'flex');
  expect(Math.abs(desktopPassword!.width - desktopSubmit!.width)).toBeLessThanOrEqual(1);
  await expect(page.getByRole('link', { name: /官方网站.*think-link\.net/i })).toBeVisible();
  await expect(page.getByRole('link', { name: /云平台.*thinklink\.manthink\.cn/i })).toBeVisible();
  await capture(page, testInfo.outputPath('login-white-logo-desktop.png'));

  await page.setViewportSize({ width: 390, height: 844 });
  await expect(promo).toBeVisible();
  await expect(form).toBeVisible();
  await expect(content).toBeVisible();
  const narrowContent = await content.boundingBox();
  const narrowForm = await form.boundingBox();
  expect(narrowContent).not.toBeNull();
  expect(narrowForm).not.toBeNull();
  expect(narrowContent!.width).toBeLessThanOrEqual(narrowForm!.width);
  expect(Math.abs((narrowContent!.x + narrowContent!.width / 2) - (narrowForm!.x + narrowForm!.width / 2))).toBeLessThanOrEqual(1);
  expect(await page.locator('.gd-login').evaluate((element) => getComputedStyle(element).gridTemplateColumns.split(' ').length)).toBe(1);
  expect(await page.evaluate(() => document.documentElement.scrollWidth <= document.documentElement.clientWidth)).toBe(true);
  await capture(page, testInfo.outputPath('login-white-logo-390x844.png'));
});

test('减少动态效果时登录品牌外链不执行过渡和悬停位移', async ({ page }) => {
  await page.emulateMedia({ reducedMotion: 'reduce' });
  await page.goto('/');
  const brandLink = page.locator('.login-brand-link').first();
  await expect(brandLink).toHaveCSS('transition-duration', '0s');
  await brandLink.hover();
  await expect(brandLink).toHaveCSS('transform', 'none');
});

test('AS923-1 填充八频点且非法跨度阻止保存', async ({ page }, testInfo) => {
  await login(page);
  await page.goto('/#/radio');
  await expect(page.getByLabel('CH1 · radio_0')).toHaveValue('921400000');
  await expect(page.getByLabel('CH5 · radio_1')).toHaveValue('922200000');
  const plan = page.getByLabel('频段计划 Channel Plan');
  await plan.selectOption('AS923-1');
  const frequencies = page.locator('[id^="radio-frequency-"]:not([id$="-mhz"])');
  await expect(frequencies).toHaveCount(8);
  await expect.poll(() => frequencies.evaluateAll((inputs) => inputs.map((input) => (input as HTMLInputElement).value))).toEqual([
    '923200000', '923400000', '923600000', '923800000',
    '924000000', '924200000', '924400000', '924600000',
  ]);
  await frequencies.first().fill('922800000');
  await frequencies.first().blur();
  await expect(page.getByRole('alert').filter({ hasText: '0.8 MHz' })).toBeVisible();
  const before = (page as TestPage).fixture!.calls.filter((call) => call.method === 'PUT' && call.path === '/api/lora').length;
  await page.getByRole('button', { name: '保存并应用' }).click();
  expect((page as TestPage).fixture!.calls.filter((call) => call.method === 'PUT' && call.path === '/api/lora')).toHaveLength(before);
  await capture(page, testInfo.outputPath('radio.png'));
});

test('保存并重新加载后频率与 radio 标签保持同下标', async ({ page }) => {
  await login(page);
  await page.goto('/#/radio');
  await expect(page.getByLabel('CH1 · radio_0', { exact: true })).toHaveValue('921400000');
  await expect(page.getByLabel('CH5 · radio_1', { exact: true })).toHaveValue('922200000');

  await page.getByLabel('CH2 · radio_0', { exact: true }).fill('921500000');
  const putResponse = page.waitForResponse((response) => (
    response.request().method() === 'PUT'
      && new URL(response.url()).pathname === '/api/lora'
      && response.ok()
  ));
  await page.getByRole('button', { name: '保存并应用' }).click();
  await putResponse;

  const putCalls = (page as TestPage).fixture!.calls.filter((call) => call.method === 'PUT' && call.path === '/api/lora');
  expect(putCalls).toHaveLength(1);
  expect(putCalls[0]?.body).not.toHaveProperty('chan_radios');

  await page.reload();
  const expectedChannels = [
    ['CH1 · radio_0', '921400000'], ['CH2 · radio_0', '921500000'],
    ['CH3 · radio_0', '921800000'], ['CH4 · radio_0', '922000000'],
    ['CH5 · radio_1', '922200000'], ['CH6 · radio_1', '922400000'],
    ['CH7 · radio_1', '922600000'], ['CH8 · radio_1', '922800000'],
  ] as const;
  for (const [label, frequency] of expectedChannels) {
    await expect(page.getByLabel(label, { exact: true })).toHaveValue(frequency);
  }
});

test('Ethernet 保存用单个 PUT 持久化供电状态', async ({ page }) => {
  await login(page);
  await page.goto('/#/ethernet');
  await page.getByText('有线网口供电', { exact: true }).click();
  await expect(page.getByRole('checkbox', { name: /有线网口供电/ })).not.toBeChecked();
  await page.getByRole('button', { name: '保存' }).click();
  await page.getByRole('dialog', { name: '保存将断开有线网口供电？' })
    .getByRole('button', { name: '确认断电并保存' }).click();

  const calls = (page as TestPage).fixture!.calls;
  const puts = calls.filter((call) => call.method === 'PUT' && call.path === '/api/ethernet');
  const powerPosts = calls.filter((call) => call.method === 'POST' && call.path === '/api/ethernet/power');
  expect(puts).toHaveLength(1);
  expect(puts[0]?.body).toMatchObject({ is_dhcp: true, power_on: false });
  expect(powerPosts).toHaveLength(0);

  await page.reload();
  await expect(page.getByRole('checkbox', { name: /有线网口供电/ })).not.toBeChecked();
});

test('LNS 精确限制每个供应商的协议并展示每种协议的驱动影响', async ({ page }, testInfo) => {
  await login(page);
  await page.goto('/#/lns');
  const vendor = page.getByLabel('供应商 Vendor');
  const protocol = page.getByLabel('协议 Protocol');
  const protocolImpact = {
    tkl_mqtt: ['Packet Forwarder', 'Packet Forwarder 的 UDP 报文由本机桥接到 ThinkLink MQTT broker。'],
    udp: ['Packet Forwarder', '通用的 Semtech UDP / GWMP 协议。'],
    bs_cups: ['BasicStation', 'TTN 推荐：先连接 CUPS 自动领取 LNS 地址与凭据。'],
    bs_lns: ['BasicStation', '使用 wss 加密直连 BasicStation LNS。'],
  } as const;
  const cases = [
    ['thinklink', [['tkl_mqtt', 'ThinkLink MQTT (默认)'], ['udp', 'Semtech UDP']]],
    ['chirpstack', [['udp', 'Semtech UDP (默认)'], ['bs_lns', 'BasicStation LNS']]],
    ['ttn', [['bs_cups', 'BasicStation CUPS (默认)'], ['bs_lns', 'BasicStation LNS'], ['udp', 'Semtech UDP']]],
  ] as const;
  for (const [vendorValue, options] of cases) {
    await vendor.selectOption(vendorValue);
    await expect(protocol.locator('option')).toHaveCount(options.length);
    for (let index = 0; index < options.length; index += 1) {
      await expect(protocol.locator('option').nth(index)).toHaveAttribute('value', options[index][0]);
      await expect(protocol.locator('option').nth(index)).toHaveText(options[index][1]);
    }
    for (const [protocolValue] of options) {
      const [driver, hint] = protocolImpact[protocolValue];
      await protocol.selectOption(protocolValue);
      await expect(page.getByRole('group', { name: '上行驱动' })).toContainText(driver);
      await expect(page.getByText(hint, { exact: true })).toBeVisible();
      if (driver === 'BasicStation') {
        await expect(page.getByText('BasicStation 与 Packet Forwarder 互斥；切换驱动会冷重启并短暂中断 LoRa 转发。', { exact: true })).toBeVisible();
      }
    }
  }
  await capture(page, testInfo.outputPath('lns.png'));
});

test('Wi-Fi 扫描仅在客户端模式出现', async ({ page }, testInfo) => {
  await login(page);
  await page.goto('/#/wifi');
  await expect(page.getByRole('button', { name: '扫描' })).toHaveCount(0);
  await page.getByRole('button', { name: '客户端' }).click();
  await page.getByRole('button', { name: '扫描' }).click();
  await expect(page.getByText('MANTHINK-5G')).toBeVisible();
  await capture(page, testInfo.outputPath('wifi.png'));
});

test('网页和下载完整保留长 JSON 及中文结尾', async ({ page }) => {
  const msg = `JSON up: ${JSON.stringify({ data: 'A'.repeat(12_000), tail: '完整 JSON 结束', escaped: '"\\\n' })}`;
  const body = `[2026-11-18 14:21:24.123 +0800] 12345 [INFO] pktfwd: ${msg}\n`;
  await page.route(/\/api\/logs(?:\/download)?(?:\?.*)?$/, async (route) => {
    if (new URL(route.request().url()).pathname.endsWith('/download')) {
      await route.fulfill({ status: 200, contentType: 'text/plain; charset=utf-8', body });
    } else {
      await route.fulfill({ json: {
        entries: [{ seq: 1, ts_ms: 12345, local_time: '2026-11-18 14:21:24.123 +0800', level: 'INFO', tag: 'pktfwd', msg }],
        last_seq: 1,
      } });
    }
  });
  await login(page);
  await page.goto('/#/logs');
  await expect(page.locator('.logs-message')).toHaveText(`[pktfwd] ${msg}`);
  const downloadEvent = page.waitForEvent('download');
  await page.getByRole('button', { name: '下载' }).click();
  const download = await downloadEvent;
  const path = await download.path();
  expect(path).not.toBeNull();
  expect(await readFile(path!, 'utf8')).toBe(body);
});

test('本地日志时间在桌面和手机宽度完整显示', async ({ page }, testInfo) => {
  await login(page);
  await page.goto('/#/logs');
  const timestamp = page.getByText('2026-11-18 14:21:24.123 +0800');
  await expect(timestamp).toBeVisible();
  await expect(timestamp).toHaveAttribute('title', '8452.000 s');
  for (const width of [1440, 390]) {
    await page.setViewportSize({ width, height: 900 });
    const bounds = await timestamp.boundingBox();
    expect(bounds).not.toBeNull();
    expect(bounds!.x).toBeGreaterThanOrEqual(0);
    expect(bounds!.x + bounds!.width).toBeLessThanOrEqual(width);
    expect(await timestamp.evaluate((element) => element.scrollWidth <= element.clientWidth)).toBe(true);
    const viewport = page.getByRole('log');
    expect(await viewport.evaluate((element) => element.scrollWidth <= element.clientWidth)).toBe(true);
    await capture(page, testInfo.outputPath(`logs-local-time-${width}.png`));
  }
});

test('蜂窝首行保持紧凑且日志控制完整', async ({ page }) => {
  await login(page);
  await page.goto('/#/cellular');
  const row = page.getByTestId('cellular-primary-row');
  await expect(row.getByRole('checkbox')).toHaveCount(2);
  await expect(page.getByLabel('串口波特率')).toHaveCount(0);
  const tops = await row.locator(':scope > *').evaluateAll((items) => items.map((item) => Math.round(item.getBoundingClientRect().top)));
  expect(new Set(tops).size).toBe(1);
  await page.goto('/#/logs');
  await expect(page.getByLabel('级别')).toBeVisible();
  await expect(page.getByLabel('组件')).toBeVisible();
  await expect(page.getByLabel('关键字过滤')).toBeVisible();
  for (const name of ['暂停', '清空', '下载']) await expect(page.getByRole('button', { name })).toBeVisible();
  await expect(page.getByRole('checkbox', { name: '自动滚动' })).toBeChecked();
});

test('文件路径、覆盖确认与上传完成形成闭环', async ({ page }, testInfo) => {
  await login(page);
  await page.goto('/#/files');
  const prefix = page.getByLabel('目标目录');
  const input = page.getByTestId('upload-input');
  await input.setInputFiles({ name: 'index.html', mimeType: 'text/html', buffer: Buffer.from('<!doctype html>') });
  await expect(page.getByLabel('已选文件').getByText('web/index.html', { exact: true })).toBeVisible();
  await page.getByRole('button', { name: '上传所选文件' }).click();
  await expect(page.getByRole('dialog', { name: '覆盖 Web 控制台文件？' })).toBeVisible();
  expect((page as TestPage).fixture!.calls.filter((call) => call.path === '/api/fs/upload?path=web%2Findex.html')).toHaveLength(0);
  await page.getByRole('button', { name: '确认覆盖并上传' }).click();
  await expect(page.getByLabel('状态： web/index.html')).toHaveText('完成');
  await expect(page.getByLabel('上传汇总')).toHaveText('1 成功 · 0 失败');
  expect((page as TestPage).fixture!.calls.filter((call) => call.path === '/api/fs/upload?path=web%2Findex.html')).toHaveLength(1);
  await prefix.fill('this-directory-name-is-too-long/');
  await input.setInputFiles({ name: 'x.txt', mimeType: 'text/plain', buffer: Buffer.from('x') });
  await expect(page.getByText('目标路径超过 30 字符')).toBeVisible();
  await expect(page.getByRole('button', { name: '上传所选文件' })).toBeDisabled();
  await capture(page, testInfo.outputPath('files.png'));
});

test('固件仅在上传成功并二次确认后请求重启', async ({ page }) => {
  await login(page);
  await page.goto('/#/firmware');
  await page.getByTestId('upload-input').setInputFiles({ name: 'gd6.bin', mimeType: 'application/octet-stream', buffer: Buffer.from('firmware') });
  await page.getByRole('button', { name: '上传固件' }).click();
  expect((page as TestPage).fixture!.calls.some((call) => call.path === '/api/firmware/upload')).toBe(false);
  await page.getByRole('button', { name: '上传并激活' }).click();
  await expect(page.getByRole('dialog', { name: '固件已上传，立即重启？' })).toBeVisible();
  expect((page as TestPage).fixture!.calls.some((call) => call.path === '/api/restart')).toBe(false);
  await page.getByRole('button', { name: '立即重启' }).click();
  await expect.poll(() => (page as TestPage).fixture!.calls.some((call) => call.path === '/api/restart')).toBe(true);
  const paths = (page as TestPage).fixture!.calls.map((call) => call.path);
  expect(paths.indexOf('/api/firmware/upload')).toBeLessThan(paths.indexOf('/api/restart'));
});

test('固件上传失败不请求重启', async ({ page }) => {
  await login(page);
  (page as TestPage).fixture!.firmwareUploadOk = false;
  await page.goto('/#/firmware');
  await page.getByTestId('upload-input').setInputFiles({ name: 'bad.bin', mimeType: 'application/octet-stream', buffer: Buffer.from('bad') });
  await page.getByRole('button', { name: '上传固件' }).click();
  await page.getByRole('button', { name: '上传并激活' }).click();
  await expect(page.getByText('固件上传失败')).toBeVisible();
  expect((page as TestPage).fixture!.calls.some((call) => call.path === '/api/restart')).toBe(false);
});

test('四种语言切换无缺失键标记', async ({ page }) => {
  await login(page);
  const language = page.locator('#shell-language');
  const cases = [
    ['zh', 'zh-CN', '概览'], ['en', 'en', 'Overview'], ['ja', 'ja', '概要'], ['es', 'es', 'Resumen'],
  ] as const;
  for (const [value, lang, heading] of cases) {
    await language.selectOption(value);
    await expect(page.locator('html')).toHaveAttribute('lang', lang);
    await expect(page.getByRole('banner').getByText(heading, { exact: true })).toBeVisible();
    await expect(page.locator('body')).not.toContainText(/⟦[^⟧]+⟧|\[missing:/i);
  }
});

test('登录并逐页显示 14 个具名路由', async ({ page }, testInfo) => {
  await page.goto('/');
  await capture(page, testInfo.outputPath('login.png'));
  await page.getByLabel('访问密码').fill('wifi!0804');
  await page.getByRole('button', { name: '登录' }).click();
  await expect(page.getByRole('navigation', { name: '主导航' })).toBeVisible();
  for (const [route, heading, landmark] of routes) {
    await page.goto(`/#/${route}`);
    await expect(page.locator('#page-content').getByRole('heading', { name: heading, exact: true })).toBeVisible();
    await expect(page.locator('#page-content').getByRole('heading', { level: 1 })).toHaveCount(1);
    await expect(page.locator('#page-content').locator(landmark)).toBeVisible();
    if (route === 'ethernet' || route === 'logs') {
      await capture(page, testInfo.outputPath(`${route}.png`));
    }
  }
});

test('亮色与深色在桌面和窄屏均无文档横向溢出', async ({ page }, testInfo) => {
  await login(page);
  for (const theme of ['light', 'dark'] as const) {
    if (await page.locator('html').getAttribute('data-theme') !== theme) {
      await page.getByRole('button', { name: '深色主题' }).click();
    }
    for (const [width, height, name] of [[1440, 950, 'overview'], [390, 844, 'narrow-shell']] as const) {
      await page.setViewportSize({ width, height });
      await page.goto('/#/overview');
      await expect(page.locator('html')).toHaveAttribute('data-theme', theme);
      await expect.poll(() => page.evaluate(() => ({ scroll: document.documentElement.scrollWidth, client: document.documentElement.clientWidth }))).toEqual({ scroll: width, client: width });
      await capture(page, testInfo.outputPath(`${name}-${theme}.png`));
    }
  }
});
