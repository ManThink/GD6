const RESET_PULSE_MS = 100;

const defaultSleep = (milliseconds) =>
  new Promise((resolve) => setTimeout(resolve, milliseconds));

export class PlatformIOHardReset {
  constructor(transport, sleep = defaultSleep) {
    this.transport = transport;
    this.sleep = sleep;
  }

  async reset() {
    await this.transport.setRTS(true);
    await this.sleep(RESET_PULSE_MS);
    await this.transport.setRTS(false);
  }
}

export function createHardReset(transport) {
  return new PlatformIOHardReset(transport);
}

export function createLoaderOptions({ transport, baudrate, terminal }) {
  return {
    transport,
    baudrate,
    terminal,
    debugLogging: false,
    resetConstructors: {
      hardReset: createHardReset,
    },
  };
}
