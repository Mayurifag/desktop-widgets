import { run } from "uebersicht";

export const powerTick = 5000;

const parsePower = (output) => {
  const source = output.match(
    /^Now drawing from '(AC Power|Battery Power)'/m,
  )?.[1];
  if (!source) return null;
  const battery = output
    .split("\n")
    .find((line) => /\bInternalBattery-/.test(line));
  const percent = battery?.match(/\b(\d{1,3})%/)?.[1] ?? null;
  const estimate = battery?.match(/\b(\d+):(\d{2}) remaining\b/);
  return {
    source,
    percent,
    minutes: estimate ? Number(estimate[1]) * 60 + Number(estimate[2]) : null,
  };
};

const systemPower = () => {
  const cache = (window.desktopWidgetPower ??= { nextCheck: 0 });
  if (Date.now() >= cache.nextCheck) {
    cache.nextCheck = Infinity;
    cache.sample = run("LC_ALL=C /usr/bin/pmset -g batt")
      .then(parsePower)
      .catch(() => null)
      .then((power) => {
        cache.nextCheck =
          Date.now() + (power?.source === "AC Power" ? 4000 : 14000);
        return power;
      });
  }
  return cache.sample;
};

export const adaptiveCommand = (sample, batteryInterval) =>
  async function () {
    const power = await systemPower();
    const source = power?.source ?? null;
    const interval = source === "AC Power" ? powerTick : batteryInterval;
    const now = Date.now();
    if (source === this.lastSource && now - this.lastRun < interval) return;
    this.lastRun = now;
    this.lastSource = source;

    try {
      const output = await (typeof sample === "string"
        ? run(sample)
        : sample(power));
      if (output === this.lastOutput) return;
      this.lastOutput = output;
      return output;
    } catch (error) {
      this.lastOutput = undefined;
      throw error;
    }
  };

export const adaptiveState = ({ output, error }) =>
  output === undefined && !error ? null : { output, error };
