export const TPL5010_FEED_CONFIG = Object.freeze({
  gpio: 39,
  frequencyHz: 4,
  lowPulseUs: 1007.080078125,
  clockDivider: 156250,
  dutyRegisterValue: 0x3FBE0,
});

// 来源：ESP-IDF 5.5.3 esp32s3/soc/gpio_reg.h，GPIO32~48 输出锁存器及其 W1TS/W1TC 别名。
const GPIO_OUT1_REG = 0x60004010;
const GPIO_OUT1_W1TS_REG = 0x60004014;
const GPIO_OUT1_W1TC_REG = 0x60004018;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/gpio_reg.h，GPIO32~48 输出使能及其 W1TS/W1TC 别名。
const GPIO_ENABLE1_REG = 0x6000402C;
const GPIO_ENABLE1_W1TS_REG = 0x60004030;
const GPIO_ENABLE1_W1TC_REG = 0x60004034;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/gpio_reg.h，GPIO39 的 GPIO Matrix 输出选择寄存器。
const GPIO_FUNC39_OUT_SEL_CFG_REG = 0x600045F0;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/io_mux_reg.h，GPIO39（MTCK）的 IO_MUX 寄存器。
const IO_MUX_GPIO39_REG = 0x600090A0;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/system_reg.h，外设时钟使能和复位寄存器。
const SYSTEM_PERIP_CLK_EN0_REG = 0x600C0018;
const SYSTEM_PERIP_RST_EN0_REG = 0x600C0020;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/ledc_reg.h，LEDC 低速 channel0 寄存器。
const LEDC_LSCH0_CONF0_REG = 0x60019000;
const LEDC_LSCH0_HPOINT_REG = 0x60019004;
const LEDC_LSCH0_DUTY_REG = 0x60019008;
const LEDC_LSCH0_CONF1_REG = 0x6001900C;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/ledc_reg.h，LEDC 低速 timer0 和全局配置寄存器。
const LEDC_LSTIMER0_CONF_REG = 0x600190A0;
const LEDC_CONF_REG = 0x600190D0;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/gpio_reg.h，GPIO39 位于 bank1 的 bit7。
const GPIO39_BANK1_MASK = 0x80;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/gpio_reg.h 与 gpio_sig_map.h。
const GPIO_OUT_SEL_MASK = 0xFFF;
const GPIO_SOFTWARE_OUTPUT = 256;
const LEDC_LS_SIG_OUT0_IDX = 73;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/io_mux_reg.h，MCU_SEL[14:12] 选择 FUNC_MTCK_GPIO39=1。
const IO_MUX_MCU_SEL_GPIO = 0x1000;
const IO_MUX_MCU_SEL_MASK = 0x7000;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/system_reg.h，LEDC 时钟使能和复位均为 bit11。
const SYSTEM_LEDC_MASK = 0x800;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/ledc_reg.h，选择 40MHz XTAL 并启用 LEDC core clock。
const LEDC_GLOBAL_CONFIG = 0x80000003;
const LEDC_GLOBAL_CONFIG_MASK = 0x80000003;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/ledc_reg.h，timer0 配置、参数更新和暂停字段。
const LEDC_TIMER_CONFIG = 0x2625AE;
const LEDC_TIMER_CONFIG_MASK = 0x01FFFFFF;
const LEDC_TIMER_PARA_UP = 0x02000000;
const LEDC_TIMER_PAUSE = 0x00400000;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/ledc_reg.h，channel0 配置和参数更新字段。
const LEDC_CHANNEL_CONFIG_MASK = 0xF;
const LEDC_CHANNEL_IDLE_HIGH = 0x8;
const LEDC_CHANNEL_OUTPUT_ENABLED = 0xC;
const LEDC_CHANNEL_PARA_UP = 0x10;

// 来源：ESP-IDF 5.5.3 esp32s3/soc/ledc_reg.h，channel0 HPOINT、DUTY 和 CONF1 字段。
const LEDC_HPOINT_MASK = 0x3FFF;
const LEDC_DUTY_MASK = 0x7FFFF;
const LEDC_DUTY_STATIC_CONFIG = 0x40100400;
const LEDC_DUTY_START = 0x80000000;

function formatRegisterValue(value) {
  return `0x${(value >>> 0).toString(16).toUpperCase().padStart(8, '0')}`;
}

export class Tpl5010FeedError extends Error {
  constructor(message, options) {
    super(message, options);
    this.name = 'Tpl5010FeedError';
    this.code = 'TPL5010_FEED_INIT_FAILED';
  }
}

export class Tpl5010FeedController {
  #loader;
  #active = false;

  constructor(loader) {
    this.#loader = loader;
  }

  get active() {
    return this.#active;
  }

  async #assertMaskedRegister(address, expected, mask) {
    const actual = (await this.#loader.readReg(address)) >>> 0;
    const actualMasked = (actual & mask) >>> 0;
    const expectedMasked = (expected & mask) >>> 0;
    if (actualMasked !== expectedMasked) {
      throw new Tpl5010FeedError(
        `寄存器 ${formatRegisterValue(address)} 读回校验失败：`
        + `期望 ${formatRegisterValue(expectedMasked)}，实际 ${formatRegisterValue(actualMasked)}`,
      );
    }
  }

  async start() {
    if (!isEsp32S3(this.#loader)) {
      return;
    }

    if (this.#active) {
      return;
    }

    try {
      await this.#loader.writeReg(GPIO_ENABLE1_W1TC_REG, GPIO39_BANK1_MASK);
      await this.#loader.writeReg(GPIO_OUT1_W1TS_REG, GPIO39_BANK1_MASK);
      await this.#loader.writeReg(
        GPIO_FUNC39_OUT_SEL_CFG_REG,
        GPIO_SOFTWARE_OUTPUT,
        GPIO_OUT_SEL_MASK,
      );
      await this.#loader.writeReg(IO_MUX_GPIO39_REG, IO_MUX_MCU_SEL_GPIO, IO_MUX_MCU_SEL_MASK);
      await this.#loader.writeReg(GPIO_ENABLE1_W1TS_REG, GPIO39_BANK1_MASK);

      // TPL5010 DONE 接 GPIO39；低到高跳变产生首次明确喂狗脉冲。
      await this.#loader.writeReg(GPIO_OUT1_W1TC_REG, GPIO39_BANK1_MASK);
      await this.#loader.writeReg(GPIO_OUT1_W1TS_REG, GPIO39_BANK1_MASK);

      await this.#loader.writeReg(SYSTEM_PERIP_CLK_EN0_REG, SYSTEM_LEDC_MASK, SYSTEM_LEDC_MASK);
      await this.#loader.writeReg(SYSTEM_PERIP_RST_EN0_REG, 0, SYSTEM_LEDC_MASK);
      await this.#loader.writeReg(LEDC_CONF_REG, LEDC_GLOBAL_CONFIG, LEDC_GLOBAL_CONFIG_MASK);
      await this.#loader.writeReg(
        LEDC_LSTIMER0_CONF_REG,
        LEDC_TIMER_CONFIG,
        LEDC_TIMER_CONFIG_MASK,
      );
      await this.#loader.writeReg(
        LEDC_LSTIMER0_CONF_REG,
        LEDC_TIMER_PARA_UP,
        LEDC_TIMER_PARA_UP,
      );
      await this.#loader.writeReg(
        LEDC_LSCH0_CONF0_REG,
        LEDC_CHANNEL_IDLE_HIGH,
        LEDC_CHANNEL_CONFIG_MASK,
      );
      await this.#loader.writeReg(LEDC_LSCH0_HPOINT_REG, 0, LEDC_HPOINT_MASK);
      await this.#loader.writeReg(
        LEDC_LSCH0_DUTY_REG,
        TPL5010_FEED_CONFIG.dutyRegisterValue,
        LEDC_DUTY_MASK,
      );
      await this.#loader.writeReg(LEDC_LSCH0_CONF1_REG, LEDC_DUTY_STATIC_CONFIG);
      await this.#loader.writeReg(LEDC_LSCH0_CONF1_REG, LEDC_DUTY_START, LEDC_DUTY_START);
      await this.#loader.writeReg(
        LEDC_LSCH0_CONF0_REG,
        LEDC_CHANNEL_OUTPUT_ENABLED,
        LEDC_CHANNEL_CONFIG_MASK,
      );
      await this.#loader.writeReg(
        LEDC_LSCH0_CONF0_REG,
        LEDC_CHANNEL_PARA_UP,
        LEDC_CHANNEL_PARA_UP,
      );

      await this.#assertMaskedRegister(SYSTEM_PERIP_CLK_EN0_REG, SYSTEM_LEDC_MASK, SYSTEM_LEDC_MASK);
      await this.#assertMaskedRegister(SYSTEM_PERIP_RST_EN0_REG, 0, SYSTEM_LEDC_MASK);
      await this.#assertMaskedRegister(LEDC_CONF_REG, LEDC_GLOBAL_CONFIG, LEDC_GLOBAL_CONFIG_MASK);
      await this.#assertMaskedRegister(
        LEDC_LSTIMER0_CONF_REG,
        LEDC_TIMER_CONFIG,
        LEDC_TIMER_CONFIG_MASK,
      );
      await this.#assertMaskedRegister(
        LEDC_LSCH0_CONF0_REG,
        LEDC_CHANNEL_OUTPUT_ENABLED,
        LEDC_CHANNEL_CONFIG_MASK,
      );
      await this.#assertMaskedRegister(LEDC_LSCH0_HPOINT_REG, 0, LEDC_HPOINT_MASK);
      await this.#assertMaskedRegister(
        LEDC_LSCH0_DUTY_REG,
        TPL5010_FEED_CONFIG.dutyRegisterValue,
        LEDC_DUTY_MASK,
      );
      await this.#assertMaskedRegister(
        LEDC_LSCH0_CONF1_REG,
        LEDC_DUTY_STATIC_CONFIG | LEDC_DUTY_START,
        0xFFFFFFFF,
      );
      await this.#assertMaskedRegister(IO_MUX_GPIO39_REG, IO_MUX_MCU_SEL_GPIO, IO_MUX_MCU_SEL_MASK);
      await this.#assertMaskedRegister(GPIO_OUT1_REG, GPIO39_BANK1_MASK, GPIO39_BANK1_MASK);
      await this.#assertMaskedRegister(GPIO_ENABLE1_REG, GPIO39_BANK1_MASK, GPIO39_BANK1_MASK);

      await this.#loader.writeReg(
        GPIO_FUNC39_OUT_SEL_CFG_REG,
        LEDC_LS_SIG_OUT0_IDX,
        GPIO_OUT_SEL_MASK,
      );
      await this.#assertMaskedRegister(
        GPIO_FUNC39_OUT_SEL_CFG_REG,
        LEDC_LS_SIG_OUT0_IDX,
        GPIO_OUT_SEL_MASK,
      );
      this.#active = true;
    } catch (cause) {
      this.#active = false;
      try {
        await this.stop({ force: true });
      } catch {
        // 恢复是尽力而为；初始化的原始失败原因必须保留给调用方。
      }
      const detail = cause instanceof Error ? cause.message : String(cause);
      throw new Tpl5010FeedError(`TPL5010 喂狗控制器初始化失败：${detail}`, { cause });
    }
  }

  async stop({ force = false } = {}) {
    if (!isEsp32S3(this.#loader)) {
      return;
    }

    if (!this.#active && !force) {
      return;
    }

    try {
      await this.#loader.writeReg(GPIO_OUT1_W1TS_REG, GPIO39_BANK1_MASK);
      await this.#loader.writeReg(
        GPIO_FUNC39_OUT_SEL_CFG_REG,
        GPIO_SOFTWARE_OUTPUT,
        GPIO_OUT_SEL_MASK,
      );
      await this.#assertMaskedRegister(GPIO_OUT1_REG, GPIO39_BANK1_MASK, GPIO39_BANK1_MASK);
      await this.#assertMaskedRegister(GPIO_ENABLE1_REG, GPIO39_BANK1_MASK, GPIO39_BANK1_MASK);
      await this.#assertMaskedRegister(
        GPIO_FUNC39_OUT_SEL_CFG_REG,
        GPIO_SOFTWARE_OUTPUT,
        GPIO_OUT_SEL_MASK,
      );
      await this.#loader.writeReg(
        LEDC_LSCH0_CONF0_REG,
        LEDC_CHANNEL_IDLE_HIGH,
        LEDC_CHANNEL_CONFIG_MASK,
      );
      await this.#loader.writeReg(
        LEDC_LSCH0_CONF0_REG,
        LEDC_CHANNEL_PARA_UP,
        LEDC_CHANNEL_PARA_UP,
      );
      await this.#loader.writeReg(
        LEDC_LSTIMER0_CONF_REG,
        LEDC_TIMER_PAUSE,
        LEDC_TIMER_PAUSE,
      );
    } finally {
      this.#active = false;
    }
  }
}

export function isEsp32S3(loader) {
  return loader?.chip?.CHIP_NAME === 'ESP32-S3';
}

export function createTpl5010Loader(
  BaseLoader,
  loaderOptions,
  {
    enabled = true,
    createController = (loader) => new Tpl5010FeedController(loader),
  } = {},
) {
  return new (class extends BaseLoader {
    constructor(options) {
      super(options);
      this.tpl5010Feed = null;
      this.tpl5010FeedAttempted = false;
    }

    async detectChip(...args) {
      const result = await super.detectChip(...args);
      if (!enabled || !isEsp32S3(this)) {
        return result;
      }

      this.tpl5010FeedAttempted = true;
      this.tpl5010Feed = createController(this);
      await this.tpl5010Feed.start();
      return result;
    }

    get tpl5010FeedActive() {
      return this.tpl5010Feed?.active === true;
    }

    async stopTpl5010Feed() {
      await this.tpl5010Feed?.stop();
    }
  })(loaderOptions);
}
