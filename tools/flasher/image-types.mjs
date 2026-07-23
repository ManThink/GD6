export const IMAGE_TYPES = ['full','app','fs','bootloader','partition','otadata'];
export const TYPE_ABBR = { full:'FULL', app:'APP', fs:'FS', bootloader:'BOOT', partition:'PART', otadata:'OTA' };
export const TYPE_SYM = { full:'● ', app:'● ', fs:'◆ ', bootloader:'⬢ ', partition:'▣ ', otadata:'◈ ' };

export function guessImageType(name='') {
  if(/-full\.bin$/i.test(name)) return 'full';
  if(/bootloader/i.test(name)) return 'bootloader';
  if(/partition/i.test(name)) return 'partition';
  if(/ota[-_ ]?data|otadata/i.test(name)) return 'otadata';
  if(/spiffs|littlefs|little_fs|fatfs|filesystem|\bfs\b|\bdata\b|sp3|\.fs\./i.test(name)) return 'fs';
  return 'app';
}
