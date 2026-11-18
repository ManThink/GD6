// 固定 UTC 偏移；与固件 ethernet_w5500_ntp_timezone_valid 的白名单保持一致。
const OFFSETS = [
  -720, -660, -600, -570, -540, -480, -420, -360, -300, -240, -210,
  -180, -120, -60, 0, 60, 120, 180, 210, 240, 270, 300, 330, 345,
  360, 390, 420, 480, 525, 540, 570, 600, 630, 660, 720, 765, 780, 840,
] as const;

export const DEFAULT_TIMEZONE = 'CST-8';

export const TIMEZONES = OFFSETS.map((offset) => {
  const hours = Math.floor(Math.abs(offset) / 60);
  const minutes = Math.abs(offset) % 60;
  const suffix = minutes ? `:${String(minutes).padStart(2, '0')}` : '';
  return {
    value: offset === 480 ? DEFAULT_TIMEZONE : `UTC${offset > 0 ? '-' : ''}${hours}${suffix}`,
    label: `UTC${offset < 0 ? '-' : '+'}${String(hours).padStart(2, '0')}:${String(minutes).padStart(2, '0')}`,
  };
});
