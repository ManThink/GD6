export const FULL_IMAGE_SIZE = 8 * 1024 * 1024;

export const FLASH_MODES = Object.freeze({
  FULL: 'full',
  PARTITION: 'partition',
});

export function createFlashPlan({
  mode,
  fullFile = null,
  partitions = [],
  eraseRequested = false,
  flashSize = 'keep',
}) {
  if (mode === FLASH_MODES.FULL) {
    if (!fullFile) {
      throw new Error('Please select a complete image / select a full image');
    }

    const dataSize = fullFile.data?.byteLength ?? fullFile.data?.length;
    if (fullFile.size !== FULL_IMAGE_SIZE || dataSize !== FULL_IMAGE_SIZE) {
      throw new Error('The complete image must be exactly 8MiB');
    }

    return {
      entries: [{
        id: 'full',
        name: fullFile.name,
        address: 0,
        addrStr: '0x0',
        data: fullFile.data,
        size: fullFile.size,
      }],
      eraseAll: true,
      flashSize: '8MB',
    };
  }

  if (mode !== FLASH_MODES.PARTITION) {
    throw new Error('Unknown flash mode');
  }

  const entries = partitions
    .filter((item) => item.on && item.file)
    .map((item) => ({
      id: item.id,
      name: item.name,
      address: item.address,
      addrStr: item.addrStr,
      data: item.file.data,
      size: item.file.size,
    }));

  if (!entries.length) {
    throw new Error('Please select a partition image');
  }

  const invalid = entries.find((item) => Number.isNaN(item.address));
  if (invalid) {
    throw new Error(`Invalid offset for ${invalid.name}: ${invalid.addrStr}`);
  }

  return {
    entries,
    eraseAll: Boolean(eraseRequested),
    flashSize,
  };
}
