export const CH_STEP = 200_000;
export const GROUP_SPAN_MAX = 800_000;

export interface FrequencyPlan {
  id: string;
  name: string;
  freqs: readonly number[];
}

interface GridPlanDefinition {
  start: number;
  span: number;
  count: number;
}

const mhz = (value: number): number => Math.round(value * 1_000_000);

const REGION_ALIAS: Readonly<Record<string, string>> = {
  CN470: 'CN470',
  'CN470-510': 'CN470',
  CN490: 'CN470',
  US915: 'US915',
  US902: 'US915',
  'US902-928': 'US915',
  AU915: 'AU915',
  'AU915-928': 'AU915',
  AS923: 'AS923',
  'AS923-1': 'AS923',
  'AS923-2': 'AS923',
  'AS923-3': 'AS923',
  'AS923-4': 'AS923',
  EU868: 'EU868',
  'EU863-870': 'EU868',
  EU433: 'EU433',
  IN865: 'IN865',
  IN868: 'IN865',
  IND868: 'IN865',
  'IN865-867': 'IN865',
  KR920: 'KR920',
  RU864: 'RU864',
};

const GRID_PLANS: Readonly<Record<string, GridPlanDefinition>> = {
  CN470: { start: 470.3, span: 1.6, count: 12 },
  US915: { start: 902.3, span: 1.6, count: 8 },
  AU915: { start: 915.2, span: 1.6, count: 8 },
};

const AS923_BASE = [923.2, 923.4, 923.6, 923.8, 924.0, 924.2, 924.4, 924.6] as const;
const AS923_OFFSET: Readonly<Record<string, number>> = { 1: 0, 2: -1.8, 3: -6.6, 4: -5.9 };

const FIXED_PLANS: Readonly<Record<string, readonly number[]>> = {
  EU868: [867.1, 867.3, 867.5, 867.7, 867.9, 868.1, 868.3, 868.5],
  EU433: [433.175, 433.375, 433.575, 433.775, 433.975, 434.175, 434.375, 434.575],
  IN865: [865.0625, 865.2625, 865.4025, 865.6025, 865.985, 866.185, 866.385, 866.585],
};

const REGION_BANDS: Readonly<Record<string, readonly [number, number]>> = {
  AS923: [915_000_000, 928_000_000],
  CN470: [470_000_000, 510_000_000],
  EU868: [863_000_000, 870_000_000],
  EU433: [433_050_000, 434_790_000],
  IN865: [865_000_000, 867_000_000],
  AU915: [915_000_000, 928_000_000],
  US915: [902_000_000, 928_000_000],
  KR920: [920_900_000, 923_300_000],
  RU864: [864_000_000, 870_000_000],
};

// 取自 SX1250 image calibration 的真实支持窗口；边界本身不被 HAL 接受。
const HARDWARE_BANDS: readonly (readonly [number, number])[] = [
  [430_000_000, 440_000_000],
  [470_000_000, 510_000_000],
  [779_000_000, 787_000_000],
  [863_000_000, 870_000_000],
  [902_000_000, 928_000_000],
];

export const EXTENDED_PLAN: Readonly<Record<string, boolean>> = {
  EU433: true,
  IN865: true,
};

export function normalizeRegion(region: unknown): string {
  const normalized = String(region ?? '').toUpperCase().trim();
  return REGION_ALIAS[normalized] ?? normalized;
}

export function plansFor(region: unknown): FrequencyPlan[] {
  const normalized = normalizeRegion(region);
  const grid = GRID_PLANS[normalized];
  if (grid) {
    return Array.from({ length: grid.count }, (_, bandIndex) => {
      const start = mhz(grid.start + bandIndex * grid.span);
      const freqs = Array.from({ length: 8 }, (_, channelIndex) => start + channelIndex * CH_STEP);
      return {
        id: `${normalized}-${bandIndex + 1}`,
        name: `子频段 ${bandIndex + 1}（${(freqs[0]! / 1_000_000).toFixed(1)}–${(freqs[7]! / 1_000_000).toFixed(1)} MHz）`,
        freqs,
      };
    });
  }

  if (normalized === 'AS923') {
    return Object.entries(AS923_OFFSET).map(([variant, offset]) => {
      const freqs = AS923_BASE.map((frequency) => mhz(Number((frequency + offset).toFixed(1))));
      return {
        id: `AS923-${variant}`,
        name: `AS923-${variant}（${(freqs[0]! / 1_000_000).toFixed(1)}–${(freqs[7]! / 1_000_000).toFixed(1)} MHz）`,
        freqs,
      };
    });
  }

  const fixed = FIXED_PLANS[normalized];
  if (!fixed) return [];
  const freqs = fixed.map(mhz);
  return [{
    id: normalized,
    name: `${normalized} ${EXTENDED_PLAN[normalized] ? '8 信道扩展计划' : '默认计划'}（${(freqs[0]! / 1_000_000).toFixed(3)}–${(freqs[7]! / 1_000_000).toFixed(3)} MHz）`,
    freqs,
  }];
}

export function validateRadioMapping(radios: readonly number[]): string | null {
  return radios.length === 8 && Array.from(radios).every((radio) => radio === 0 || radio === 1)
    ? null
    : 'radio.validation.radioMapping';
}

export function validateFrequencies(
  freqs: readonly number[],
  region: unknown,
  radios: readonly number[],
): string | null {
  if (freqs.length !== 8) {
    return 'radio.validation.eightRequired';
  }
  if (validateRadioMapping(radios)) return 'radio.validation.radioMapping';
  const rawValues: readonly (number | undefined)[] = Array.from(freqs);
  if (rawValues.some((frequency) => typeof frequency !== 'number')) return 'radio.validation.eightRequired';
  const values = rawValues as readonly [number, number, number, number, number, number, number, number];
  if (values.some((frequency) => !Number.isFinite(frequency))) return 'radio.validation.finite';
  if (values.some((frequency) => !Number.isSafeInteger(frequency))) return 'radio.validation.safeInteger';
  if (values.some((frequency) => frequency <= 0)) return 'radio.validation.eightRequired';
  const withinHardwareBand = values.every((frequency) => HARDWARE_BANDS.some(
    ([minimum, maximum]) => frequency > minimum && frequency < maximum,
  ));
  if (!withinHardwareBand) return 'radio.validation.hardwareBand';

  const normalizedRegion = region === undefined ? '' : normalizeRegion(region);
  const regionBand = REGION_BANDS[normalizedRegion];
  if (regionBand) {
    const [minimum, maximum] = regionBand;
    if (values.some((frequency) => frequency < minimum || frequency > maximum)) {
      return 'radio.validation.regionBand';
    }
  }

  for (const radio of [0, 1] as const) {
    const frequencies = values.filter((_frequency, index) => radios[index] === radio);
    if (frequencies.some((frequency, index) => index > 0 && frequency <= frequencies[index - 1]!)) {
      return 'radio.validation.ascending';
    }
    if (Math.max(...frequencies) - Math.min(...frequencies) > GROUP_SPAN_MAX) {
      return radio === 0 ? 'radio.validation.radio0Span' : 'radio.validation.radio1Span';
    }
  }
  return null;
}

export function matchPlan(plans: readonly FrequencyPlan[], freqs: readonly number[]): string {
  return plans.find((plan) => (
    plan.freqs.length === freqs.length
    && plan.freqs.every((frequency, index) => frequency === freqs[index])
  ))?.id ?? '';
}
