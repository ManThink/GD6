import { describe, expect, it } from 'vitest';

import {
  matchPlan,
  normalizeRegion,
  plansFor,
  validateFrequencies,
  validateRadioMapping,
  type FrequencyPlan,
} from './plans';

const FOUR_BY_FOUR = [0, 0, 0, 0, 1, 1, 1, 1] as const;
const EU868_RADIOS = [0, 0, 0, 0, 0, 1, 1, 1] as const;
const REQUIRED_REGIONS = ['AS923', 'CN470', 'EU868', 'EU433', 'IN865', 'AU915', 'US915'] as const;

const BANDS: Readonly<Record<(typeof REQUIRED_REGIONS)[number], readonly [number, number]>> = {
  AS923: [915_000_000, 928_000_000],
  CN470: [470_000_000, 510_000_000],
  EU868: [863_000_000, 870_000_000],
  EU433: [433_050_000, 434_790_000],
  IN865: [865_000_000, 867_000_000],
  AU915: [915_000_000, 928_000_000],
  US915: [902_000_000, 928_000_000],
};

const REQUIRED_JOIN_CHANNELS: Partial<Record<(typeof REQUIRED_REGIONS)[number], readonly number[]>> = {
  EU868: [868_100_000, 868_300_000, 868_500_000],
  EU433: [433_175_000, 433_375_000, 433_575_000],
  IN865: [865_062_500, 865_402_500, 865_985_000],
};

function expectContiguousGrid(plans: readonly FrequencyPlan[], starts: readonly number[]) {
  expect(plans).toHaveLength(starts.length);
  plans.forEach((plan, planIndex) => {
    expect(plan.freqs).toEqual(
      Array.from({ length: 8 }, (_, channelIndex) => starts[planIndex]! + channelIndex * 200_000),
    );
  });
}

describe('射频计划数据', () => {
  it('精确提供 7 个区域共 35 个计划', () => {
    const counts = {
      AS923: plansFor('AS923').length,
      CN470: plansFor('CN470').length,
      EU868: plansFor('EU868').length,
      EU433: plansFor('EU433').length,
      IN865: plansFor('IN865').length,
      AU915: plansFor('AU915').length,
      US915: plansFor('US915').length,
    };

    expect(counts).toEqual({ AS923: 4, CN470: 12, EU868: 1, EU433: 1, IN865: 1, AU915: 8, US915: 8 });
    expect(Object.values(counts).reduce((sum, count) => sum + count, 0)).toBe(35);
  });

  it('精确移植三个栅格区域的起点、步进和计划编号', () => {
    const cn470 = plansFor('CN470');
    const us915 = plansFor('US915');
    const au915 = plansFor('AU915');

    expect(cn470.map((plan) => plan.id)).toEqual(Array.from({ length: 12 }, (_, index) => `CN470-${index + 1}`));
    expect(us915.map((plan) => plan.id)).toEqual(Array.from({ length: 8 }, (_, index) => `US915-${index + 1}`));
    expect(au915.map((plan) => plan.id)).toEqual(Array.from({ length: 8 }, (_, index) => `AU915-${index + 1}`));
    expectContiguousGrid(cn470, [
      470_300_000, 471_900_000, 473_500_000, 475_100_000, 476_700_000, 478_300_000,
      479_900_000, 481_500_000, 483_100_000, 484_700_000, 486_300_000, 487_900_000,
    ]);
    expectContiguousGrid(us915, [
      902_300_000, 903_900_000, 905_500_000, 907_100_000,
      908_700_000, 910_300_000, 911_900_000, 913_500_000,
    ]);
    expectContiguousGrid(au915, [
      915_200_000, 916_800_000, 918_400_000, 920_000_000,
      921_600_000, 923_200_000, 924_800_000, 926_400_000,
    ]);
  });

  it('精确移植 AS923 四个变体和三个固定计划', () => {
    expect(plansFor('AS923').map((plan) => ({ id: plan.id, freqs: plan.freqs }))).toEqual([
      { id: 'AS923-1', freqs: [923_200_000, 923_400_000, 923_600_000, 923_800_000, 924_000_000, 924_200_000, 924_400_000, 924_600_000] },
      { id: 'AS923-2', freqs: [921_400_000, 921_600_000, 921_800_000, 922_000_000, 922_200_000, 922_400_000, 922_600_000, 922_800_000] },
      { id: 'AS923-3', freqs: [916_600_000, 916_800_000, 917_000_000, 917_200_000, 917_400_000, 917_600_000, 917_800_000, 918_000_000] },
      { id: 'AS923-4', freqs: [917_300_000, 917_500_000, 917_700_000, 917_900_000, 918_100_000, 918_300_000, 918_500_000, 918_700_000] },
    ]);
    expect(plansFor('EU868')[0]?.freqs).toEqual([
      867_100_000, 867_300_000, 867_500_000, 867_700_000,
      867_900_000, 868_100_000, 868_300_000, 868_500_000,
    ]);
    expect(plansFor('EU433')[0]?.freqs).toEqual([
      433_175_000, 433_375_000, 433_575_000, 433_775_000,
      433_975_000, 434_175_000, 434_375_000, 434_575_000,
    ]);
    expect(plansFor('IN865')[0]?.freqs).toEqual([
      865_062_500, 865_262_500, 865_402_500, 865_602_500,
      865_985_000, 866_185_000, 866_385_000, 866_585_000,
    ]);
  });

  it('每个计划都有 8 个正频率、保持升序、两组跨度不超过 800 kHz 且位于法定频段', () => {
    for (const region of REQUIRED_REGIONS) {
      const [bandMin, bandMax] = BANDS[region];
      for (const plan of plansFor(region)) {
        expect(plan.freqs, `${region}/${plan.id}`).toHaveLength(8);
        expect(plan.freqs.every((frequency) => frequency > 0), `${region}/${plan.id}`).toBe(true);
        expect(plan.freqs, `${region}/${plan.id}`).toEqual([...plan.freqs].sort((left, right) => left - right));
        expect(plan.freqs[3]! - plan.freqs[0]!, `${region}/${plan.id}/radio_1`).toBeLessThanOrEqual(800_000);
        expect(plan.freqs[7]! - plan.freqs[4]!, `${region}/${plan.id}/radio_0`).toBeLessThanOrEqual(800_000);
        expect(plan.freqs[0]!, `${region}/${plan.id}`).toBeGreaterThanOrEqual(bandMin);
        expect(plan.freqs[7]!, `${region}/${plan.id}`).toBeLessThanOrEqual(bandMax);
      }
    }
  });

  it('EU868、EU433、IN865 计划包含全部默认入网信道', () => {
    for (const [region, mandatory] of Object.entries(REQUIRED_JOIN_CHANNELS)) {
      const plan = plansFor(region)[0];
      expect(plan).toBeDefined();
      for (const frequency of mandatory) expect(plan?.freqs).toContain(frequency);
    }
  });
});

describe('区域别名与纯规则', () => {
  it.each([
    ['CN470', 'CN470'], ['CN470-510', 'CN470'], ['CN490', 'CN470'],
    ['US915', 'US915'], ['US902', 'US915'], ['US902-928', 'US915'],
    ['AU915', 'AU915'], ['AU915-928', 'AU915'],
    ['AS923', 'AS923'], ['AS923-1', 'AS923'], ['AS923-2', 'AS923'], ['AS923-3', 'AS923'], ['AS923-4', 'AS923'],
    ['EU868', 'EU868'], ['EU863-870', 'EU868'], ['EU433', 'EU433'],
    ['IN865', 'IN865'], ['IN868', 'IN865'], ['IND868', 'IN865'], ['IN865-867', 'IN865'],
    ['KR920', 'KR920'], ['RU864', 'RU864'], ['  us902  ', 'US915'],
  ])('把 %s 精确归一为 %s', (alias, canonical) => {
    expect(normalizeRegion(alias)).toBe(canonical);
  });

  it('未知区域保持大写规范形式且没有虚构计划', () => {
    expect(normalizeRegion(' custom-band ')).toBe('CUSTOM-BAND');
    expect(plansFor('KR920')).toEqual([]);
    expect(plansFor('RU864')).toEqual([]);
  });

  it('校验缺失频点和两条射频链跨度', () => {
    expect(validateFrequencies([1, 2, 3], undefined, FOUR_BY_FOUR)).not.toBeNull();
    expect(validateFrequencies([0, 200_000, 400_000, 600_000, 800_000, 1_000_000, 1_200_000, 1_400_000], undefined, FOUR_BY_FOUR)).not.toBeNull();
    expect(validateFrequencies([920_000_000, 920_200_000, 920_400_000, 921_000_000, 921_200_000, 921_400_000, 921_600_000, 921_800_000], undefined, FOUR_BY_FOUR)).not.toBeNull();
    expect(validateFrequencies([920_000_000, 920_200_000, 920_400_000, 920_600_000, 921_000_000, 921_200_000, 921_400_000, 922_000_000], undefined, FOUR_BY_FOUR)).not.toBeNull();
    expect(validateFrequencies([920_000_000, 920_200_000, 920_400_000, 920_800_000, 921_000_000, 921_200_000, 921_400_000, 921_800_000], undefined, FOUR_BY_FOUR)).toBeNull();
  });

  it.each([
    [Number.NaN, 'radio.validation.finite'],
    [Number.POSITIVE_INFINITY, 'radio.validation.finite'],
    [Number.NEGATIVE_INFINITY, 'radio.validation.finite'],
    [1e308, 'radio.validation.safeInteger'],
    [Number.MAX_SAFE_INTEGER + 1, 'radio.validation.safeInteger'],
  ])('拒绝非有限值或不安全整数 %s', (invalid, expected) => {
    const frequencies = [
      920_000_000, 920_200_000, 920_400_000, 920_600_000,
      921_000_000, 921_200_000, 921_400_000, invalid,
    ];

    expect(validateFrequencies(frequencies, 'AS923', FOUR_BY_FOUR)).toBe(expected);
  });

  it('要求同一 radio 内频点严格升序', () => {
    expect(validateFrequencies([
      920_000_000, 920_400_000, 920_200_000, 920_600_000,
      921_000_000, 921_200_000, 921_400_000, 921_600_000,
    ], 'AS923', FOUR_BY_FOUR)).toBe('radio.validation.ascending');
    expect(validateFrequencies([
      920_000_000, 920_200_000, 920_200_000, 920_600_000,
      921_000_000, 921_200_000, 921_400_000, 921_600_000,
    ], 'AS923', FOUR_BY_FOUR)).toBe('radio.validation.ascending');
  });

  it('拒绝 length 为 8 但包含空洞的稀疏数组', () => {
    const sparse = new Array<number>(8);
    sparse[0] = 920_000_000;
    sparse[7] = 921_600_000;

    expect(validateFrequencies(sparse, 'AS923', FOUR_BY_FOUR)).toBe('radio.validation.eightRequired');
  });

  it('按归一化区域限制法定频段，并为未知区域应用 SX1250 硬件频段', () => {
    expect(validateFrequencies([
      902_300_000, 902_500_000, 902_700_000, 902_900_000,
      903_100_000, 903_300_000, 903_500_000, 903_700_000,
    ], 'as923-2', FOUR_BY_FOUR)).toBe('radio.validation.regionBand');
    expect(validateFrequencies([
      700_000_000, 700_200_000, 700_400_000, 700_600_000,
      701_000_000, 701_200_000, 701_400_000, 701_600_000,
    ], 'custom-band', FOUR_BY_FOUR)).toBe('radio.validation.hardwareBand');
    expect(validateFrequencies([
      920_000_000, 920_200_000, 920_400_000, 920_600_000,
      921_000_000, 921_200_000, 921_400_000, 921_600_000,
    ], undefined, FOUR_BY_FOUR)).toBeNull();
  });

  it('校验 radio 映射并允许跨 radio 边界重叠', () => {
    expect(validateRadioMapping([])).toBe('radio.validation.radioMapping');
    expect(validateRadioMapping([0, 0, 0, 0, 1, 1, 1, 2])).toBe('radio.validation.radioMapping');
    expect(validateRadioMapping(EU868_RADIOS)).toBeNull();

    expect(validateFrequencies([
      921_100_000, 921_300_000, 921_500_000, 921_700_000,
      921_700_000, 921_900_000, 922_100_000, 922_300_000,
    ], 'KR920', FOUR_BY_FOUR)).toBeNull();
  });

  it('EU868 五比三射频映射通过计划频率校验', () => {
    expect(validateFrequencies(plansFor('EU868')[0]!.freqs, 'EU868', EU868_RADIOS)).toBeNull();
  });

  it('拒绝包含空洞的稀疏 radio 映射', () => {
    const sparse = new Array<number>(8);
    sparse[0] = 0;
    sparse[7] = 1;

    expect(validateRadioMapping(sparse)).toBe('radio.validation.radioMapping');
  });

  it('分别报告 radio0 与 radio1 的跨度错误', () => {
    expect(validateFrequencies([
      920_000_000, 920_200_000, 920_400_000, 921_000_000,
      921_200_000, 921_400_000, 921_600_000, 921_800_000,
    ], 'AS923', FOUR_BY_FOUR)).toBe('radio.validation.radio0Span');
    expect(validateFrequencies([
      920_000_000, 920_200_000, 920_400_000, 920_600_000,
      921_000_000, 921_200_000, 921_400_000, 922_000_000,
    ], 'AS923', FOUR_BY_FOUR)).toBe('radio.validation.radio1Span');
  });

  it('匹配计划按原顺序精确比较，且匹配和校验均不编辑调用方数组', () => {
    const frequencies = [923_400_000, 923_200_000, 923_000_000, 922_800_000, 922_600_000, 922_400_000, 922_200_000, 922_000_000];
    const original = [...frequencies];

    expect(matchPlan(plansFor('AS923'), frequencies)).toBe('');
    expect(validateFrequencies(frequencies, undefined, FOUR_BY_FOUR)).toBe('radio.validation.ascending');
    expect(frequencies).toEqual(original);
    expect(matchPlan(plansFor('AS923'), [
      922_200_000, 922_000_000, 922_400_000, 922_600_000,
      922_800_000, 923_000_000, 923_200_000, 923_400_000,
    ])).toBe('');
    expect(matchPlan(plansFor('AS923'), [1, 2, 3, 4, 5, 6, 7, 8])).toBe('');
  });
});
