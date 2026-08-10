import assert from 'node:assert/strict';
import test from 'node:test';
import {
  TPL5010_FEED_CONFIG,
  Tpl5010FeedController,
  Tpl5010FeedError,
  createTpl5010Loader,
  isEsp32S3,
} from './tpl5010-feed.mjs';

const REG = Object.freeze({
  GPIO_OUT1: 0x60004010,
  GPIO_OUT1_W1TS: 0x60004014,
  GPIO_OUT1_W1TC: 0x60004018,
  GPIO_ENABLE1: 0x6000402C,
  GPIO_ENABLE1_W1TS: 0x60004030,
  GPIO_ENABLE1_W1TC: 0x60004034,
  GPIO_FUNC39_OUT_SEL: 0x600045F0,
  IO_MUX_GPIO39: 0x600090A0,
  SYSTEM_PERIP_CLK_EN0: 0x600C0018,
  SYSTEM_PERIP_RST_EN0: 0x600C0020,
  LEDC_LSCH0_CONF0: 0x60019000,
  LEDC_LSCH0_HPOINT: 0x60019004,
  LEDC_LSCH0_DUTY: 0x60019008,
  LEDC_LSCH0_CONF1: 0x6001900C,
  LEDC_LSTIMER0_CONF: 0x600190A0,
  LEDC_CONF: 0x600190D0,
});

function createRegisterLoader({ readOverrides = new Map() } = {}) {
  const calls = [];
  const registers = new Map();
  const writeOnlyMasks = new Map([
    [REG.LEDC_LSTIMER0_CONF, 0x02000000],
    [REG.LEDC_LSCH0_CONF0, 0x10],
  ]);
  const aliases = new Map([
    [0x60004014, [0x60004010, 'set']],
    [0x60004018, [0x60004010, 'clear']],
    [0x60004030, [0x6000402C, 'set']],
    [0x60004034, [0x6000402C, 'clear']],
  ]);
  return {
    chip: { CHIP_NAME: 'ESP32-S3' },
    calls,
    async writeReg(address, value, mask = 0xFFFFFFFF) {
      calls.push(['write', address, value >>> 0, mask >>> 0]);
      const oldValue = registers.get(address) ?? 0;
      const persistentMask = (mask & ~(writeOnlyMasks.get(address) ?? 0)) >>> 0;
      registers.set(address, ((oldValue & ~persistentMask) | (value & persistentMask)) >>> 0);
      const alias = aliases.get(address);
      if (alias) {
        const [target, operation] = alias;
        const targetValue = registers.get(target) ?? 0;
        registers.set(target, operation === 'set'
          ? (targetValue | value) >>> 0
          : (targetValue & ~value) >>> 0);
      }
    },
    async readReg(address) {
      calls.push(['read', address]);
      return (readOverrides.get(address) ?? registers.get(address) ?? 0) >>> 0;
    },
  };
}

test('4Hz 波形每周期产生约 1ms 低电平', () => {
  assert.equal(TPL5010_FEED_CONFIG.clockDivider, 156250);
  assert.equal(TPL5010_FEED_CONFIG.dutyRegisterValue, 0x3FBE0);
  assert.equal(TPL5010_FEED_CONFIG.frequencyHz, 4);
  assert.ok(TPL5010_FEED_CONFIG.lowPulseUs >= 1000);
  assert.ok(TPL5010_FEED_CONFIG.lowPulseUs < 1020);
});

test('芯片门控只接受准确的 ESP32-S3 名称', () => {
  assert.equal(isEsp32S3({ chip: { CHIP_NAME: 'ESP32-S3' } }), true);
  assert.equal(isEsp32S3({ chip: { CHIP_NAME: 'ESP32-S2' } }), false);
  assert.equal(isEsp32S3({ chip: null }), false);
});

test('启动先禁用 GPIO39、预置高电平并产生首次软件上升沿', async () => {
  const loader = createRegisterLoader();
  const controller = new Tpl5010FeedController(loader);

  await controller.start();

  assert.deepEqual(loader.calls.slice(0, 9), [
    ['write', REG.GPIO_ENABLE1_W1TC, 0x80, 0xFFFFFFFF],
    ['write', REG.GPIO_OUT1_W1TS, 0x80, 0xFFFFFFFF],
    ['write', REG.GPIO_FUNC39_OUT_SEL, 256, 0xFFF],
    ['write', REG.IO_MUX_GPIO39, 0x1000, 0x7000],
    ['write', REG.GPIO_ENABLE1_W1TS, 0x80, 0xFFFFFFFF],
    ['write', REG.GPIO_OUT1_W1TC, 0x80, 0xFFFFFFFF],
    ['write', REG.GPIO_OUT1_W1TS, 0x80, 0xFFFFFFFF],
    ['write', REG.SYSTEM_PERIP_CLK_EN0, 0x800, 0x800],
    ['write', REG.SYSTEM_PERIP_RST_EN0, 0, 0x800],
  ]);
  assert.equal(controller.active, true);
});

test('启动按顺序配置 LEDC duty 并以 Matrix 路由作为最后一次写入', async () => {
  const loader = createRegisterLoader();
  const controller = new Tpl5010FeedController(loader);

  await controller.start();

  const writes = loader.calls.filter(([operation]) => operation === 'write');
  assert.deepEqual(writes.slice(9), [
    ['write', REG.LEDC_CONF, 0x80000003, 0x80000003],
    ['write', REG.LEDC_LSTIMER0_CONF, 0x2625AE, 0x01FFFFFF],
    ['write', REG.LEDC_LSTIMER0_CONF, 0x02000000, 0x02000000],
    ['write', REG.LEDC_LSCH0_CONF0, 0x8, 0xF],
    ['write', REG.LEDC_LSCH0_HPOINT, 0, 0x3FFF],
    ['write', REG.LEDC_LSCH0_DUTY, 0x3FBE0, 0x7FFFF],
    ['write', REG.LEDC_LSCH0_CONF1, 0x40100400, 0xFFFFFFFF],
    ['write', REG.LEDC_LSCH0_CONF1, 0x80000000, 0x80000000],
    ['write', REG.LEDC_LSCH0_CONF0, 0xC, 0xF],
    ['write', REG.LEDC_LSCH0_CONF0, 0x10, 0x10],
    ['write', REG.GPIO_FUNC39_OUT_SEL, 73, 0xFFF],
  ]);
});

test('启动允许 PARA_UP 只写触发位读回为 0 且仍执行触发写入', async () => {
  const loader = createRegisterLoader();
  const controller = new Tpl5010FeedController(loader);

  await controller.start();

  assert.equal(controller.active, true);
  assert.equal((await loader.readReg(REG.LEDC_LSTIMER0_CONF)) & 0x02000000, 0);
  assert.equal((await loader.readReg(REG.LEDC_LSCH0_CONF0)) & 0x10, 0);
  assert.ok(loader.calls.some((call) => (
    call[0] === 'write'
    && call[1] === REG.LEDC_LSTIMER0_CONF
    && call[2] === 0x02000000
    && call[3] === 0x02000000
  )));
  assert.ok(loader.calls.some((call) => (
    call[0] === 'write'
    && call[1] === REG.LEDC_LSCH0_CONF0
    && call[2] === 0x10
    && call[3] === 0x10
  )));
});

test('启动读回全部关键寄存器并正确处理 bit31', async () => {
  const loader = createRegisterLoader();
  const controller = new Tpl5010FeedController(loader);

  await controller.start();

  assert.deepEqual(
    loader.calls.filter(([operation]) => operation === 'read'),
    [
      ['read', REG.SYSTEM_PERIP_CLK_EN0],
      ['read', REG.SYSTEM_PERIP_RST_EN0],
      ['read', REG.LEDC_CONF],
      ['read', REG.LEDC_LSTIMER0_CONF],
      ['read', REG.LEDC_LSCH0_CONF0],
      ['read', REG.LEDC_LSCH0_HPOINT],
      ['read', REG.LEDC_LSCH0_DUTY],
      ['read', REG.LEDC_LSCH0_CONF1],
      ['read', REG.IO_MUX_GPIO39],
      ['read', REG.GPIO_OUT1],
      ['read', REG.GPIO_ENABLE1],
      ['read', REG.GPIO_FUNC39_OUT_SEL],
    ],
  );
});

test('读回值不匹配时错误包含地址、期望值、实际值并保留 cause', async () => {
  const loader = createRegisterLoader({
    readOverrides: new Map([[REG.LEDC_CONF, 0]]),
  });
  const controller = new Tpl5010FeedController(loader);

  await assert.rejects(controller.start(), (error) => {
    assert.ok(error instanceof Tpl5010FeedError);
    assert.equal(error.code, 'TPL5010_FEED_INIT_FAILED');
    assert.match(error.message, /0x600190D0.*0x80000003.*0x00000000/);
    assert.ok(error.cause instanceof Tpl5010FeedError);
    return true;
  });
  assert.equal(controller.active, false);
});

test('部分初始化失败会尽力恢复 GPIO39 高电平且不报告 active', async () => {
  const loader = createRegisterLoader();
  const originalWriteReg = loader.writeReg.bind(loader);
  const originalCause = new Error('模拟 LEDC 配置失败');
  let failed = false;
  loader.writeReg = async (address, value, mask) => {
    if (address === REG.LEDC_CONF && !failed) {
      failed = true;
      throw originalCause;
    }
    return originalWriteReg(address, value, mask);
  };
  const controller = new Tpl5010FeedController(loader);

  await assert.rejects(controller.start(), (error) => {
    assert.ok(error instanceof Tpl5010FeedError);
    assert.equal(error.cause, originalCause);
    return true;
  });
  assert.equal(controller.active, false);
  assert.deepEqual(loader.calls.slice(-8), [
    ['write', REG.GPIO_OUT1_W1TS, 0x80, 0xFFFFFFFF],
    ['write', REG.GPIO_FUNC39_OUT_SEL, 256, 0xFFF],
    ['read', REG.GPIO_OUT1],
    ['read', REG.GPIO_ENABLE1],
    ['read', REG.GPIO_FUNC39_OUT_SEL],
    ['write', REG.LEDC_LSCH0_CONF0, 0x8, 0xF],
    ['write', REG.LEDC_LSCH0_CONF0, 0x10, 0x10],
    ['write', REG.LEDC_LSTIMER0_CONF, 0x00400000, 0x00400000],
  ]);
});

test('停止先交接软件高电平，再关闭 channel 并 pause timer', async () => {
  const loader = createRegisterLoader();
  const controller = new Tpl5010FeedController(loader);
  await controller.start();
  const startCallCount = loader.calls.length;

  await controller.stop();

  assert.deepEqual(loader.calls.slice(startCallCount), [
    ['write', REG.GPIO_OUT1_W1TS, 0x80, 0xFFFFFFFF],
    ['write', REG.GPIO_FUNC39_OUT_SEL, 256, 0xFFF],
    ['read', REG.GPIO_OUT1],
    ['read', REG.GPIO_ENABLE1],
    ['read', REG.GPIO_FUNC39_OUT_SEL],
    ['write', REG.LEDC_LSCH0_CONF0, 0x8, 0xF],
    ['write', REG.LEDC_LSCH0_CONF0, 0x10, 0x10],
    ['write', REG.LEDC_LSTIMER0_CONF, 0x00400000, 0x00400000],
  ]);
  assert.equal(controller.active, false);
});

test('start 和 stop 幂等，未启动 stop 不写寄存器', async () => {
  const loader = createRegisterLoader();
  const controller = new Tpl5010FeedController(loader);

  await controller.stop();
  assert.deepEqual(loader.calls, []);

  await controller.start();
  const activeCallCount = loader.calls.length;
  await controller.start();
  assert.equal(loader.calls.length, activeCallCount);

  await controller.stop();
  const stoppedCallCount = loader.calls.length;
  await controller.stop();
  assert.equal(loader.calls.length, stoppedCallCount);
});

test('非 ESP32-S3 调用 start 不访问寄存器且保持 inactive', async () => {
  const loader = createRegisterLoader();
  loader.chip.CHIP_NAME = 'ESP32-S2';
  const controller = new Tpl5010FeedController(loader);

  await controller.start();

  assert.deepEqual(loader.calls, []);
  assert.equal(controller.active, false);
});

test('非 ESP32-S3 强制 stop 也不访问寄存器', async () => {
  const loader = createRegisterLoader();
  loader.chip.CHIP_NAME = 'ESP32-S2';
  const controller = new Tpl5010FeedController(loader);

  await controller.stop({ force: true });

  assert.deepEqual(loader.calls, []);
  assert.equal(controller.active, false);
});

function createFakeBaseLoader(events, chipName = 'ESP32-S3') {
  return class FakeBaseLoader {
    constructor(options) {
      this.options = options;
      this.chip = null;
    }

    async detectChip() {
      events.push('base-detect-start');
      this.chip = { CHIP_NAME: chipName };
      events.push('base-detect-complete');
      return this.chip;
    }

    async main() {
      await this.detectChip();
      events.push('base-main-after-detect');
    }

    async writeReg() {
      events.push('register-access');
    }
  };
}

test('S3 loader 在 detectChip 后、父类 main 后续动作前启动喂狗，并暴露清理接口', async () => {
  const events = [];
  const controller = {
    active: false,
    async start() {
      events.push('feed-start');
      this.active = true;
    },
    async stop() {
      events.push('feed-stop');
      this.active = false;
    },
  };
  const loader = createTpl5010Loader(createFakeBaseLoader(events), { baudrate: 115200 }, {
    enabled: true,
    createController: () => controller,
  });

  await loader.main();

  assert.deepEqual(events, [
    'base-detect-start',
    'base-detect-complete',
    'feed-start',
    'base-main-after-detect',
  ]);
  assert.equal(loader.tpl5010FeedAttempted, true);
  assert.equal(loader.tpl5010FeedActive, true);
  await loader.stopTpl5010Feed();
  assert.equal(loader.tpl5010FeedActive, false);
  assert.deepEqual(events.at(-1), 'feed-stop');
});

test('禁用的 S3 loader 不构造或启动 controller', async () => {
  const events = [];
  let controllerCreations = 0;
  const loader = createTpl5010Loader(createFakeBaseLoader(events), {}, {
    enabled: false,
    createController: () => {
      controllerCreations += 1;
      return { active: true, async start() {} };
    },
  });

  await loader.main();

  assert.equal(controllerCreations, 0);
  assert.equal(loader.tpl5010FeedAttempted, false);
  assert.equal(loader.tpl5010FeedActive, false);
  assert.equal(events.includes('register-access'), false);
});

test('ESP32、ESP32-S2 和 ESP32-C3 loader 不构造 controller 或访问寄存器', async () => {
  for (const chipName of ['ESP32', 'ESP32-S2', 'ESP32-C3']) {
    const events = [];
    let controllerCreations = 0;
    const loader = createTpl5010Loader(createFakeBaseLoader(events, chipName), {}, {
      enabled: true,
      createController: () => {
        controllerCreations += 1;
        return { active: false, async start() {} };
      },
    });

    await loader.main();

    assert.equal(controllerCreations, 0, chipName);
    assert.equal(loader.tpl5010FeedAttempted, false, chipName);
    assert.equal(events.includes('register-access'), false, chipName);
  }
});

test('S3 loader 的 start 失败原样中断父类 main 后续流程', async () => {
  const events = [];
  const startError = new Error('启动喂狗失败');
  const loader = createTpl5010Loader(createFakeBaseLoader(events), {}, {
    createController: () => ({
      active: false,
      async start() {
        events.push('feed-start');
        throw startError;
      },
    }),
  });

  await assert.rejects(loader.main(), (error) => error === startError);

  assert.deepEqual(events, [
    'base-detect-start',
    'base-detect-complete',
    'feed-start',
  ]);
  assert.equal(loader.tpl5010FeedAttempted, true);
  assert.equal(loader.tpl5010FeedActive, false);
});
