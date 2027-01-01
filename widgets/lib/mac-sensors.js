import { run } from "uebersicht";
import { powerTick } from "./power-refresh";

const kB = 1000;
const MB = 1000 * kB;
export const GB = 1000 * MB;
export const formatMemory = (bytes) => {
  if (bytes < kB) return `${bytes} B`;
  if (bytes < MB) return `${Math.round(bytes / kB)} kB`;
  if (bytes < GB) return `${Math.round(bytes / MB)} MB`;
  return `${(bytes / GB).toFixed(1)} GB`;
};

export const readSensors = () => {
  const now = Date.now();
  if (!(now < window.desktopWidgetSensors?.expires)) {
    window.desktopWidgetSensors = {
      expires: now + powerTick,
      sample: run("/opt/homebrew/bin/macmon pipe -s 1 -i 100")
        .then(JSON.parse)
        .catch(() => null),
    };
  }
  return window.desktopWidgetSensors.sample;
};
