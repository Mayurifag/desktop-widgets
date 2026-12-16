import { run } from "uebersicht";
import { powerTick } from "./power-refresh";

const MiB = 1024 ** 2;
export const GiB = 1024 ** 3;
export const formatMemory = (bytes) => {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < MiB) return `${Math.round(bytes / 1024)} KiB`;
  if (bytes < GiB) return `${Math.round(bytes / MiB)} MiB`;
  return `${(bytes / GiB).toFixed(1)} GiB`;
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
