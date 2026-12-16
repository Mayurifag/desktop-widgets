import { run } from "uebersicht";
import { panel } from "./lib/desktop-status";
import { diskPanel, readDiskSpace } from "./lib/disk-space";
import { formatMemory, readSensors } from "./lib/mac-sensors";
import { adaptiveCommand, adaptiveState, powerTick } from "./lib/power-refresh";

export const command = adaptiveCommand(async (power) => {
  const [sample, disks, accessories] = await Promise.all([
    readSensors(),
    readDiskSpace(),
    run("/usr/bin/osascript -l JavaScript ./desktop-status/accessories.jxa")
      .then(JSON.parse)
      .catch(() => null),
  ]);
  return {
    power,
    swap: sample?.memory?.swap_usage,
    cpu: sample?.temp?.cpu_temp_avg,
    fans: (sample?.fans ?? []).map((fan) => fan.rpm),
    accessories,
    disks,
  };
}, 60000);
export const refreshFrequency = powerTick;
export const updateState = adaptiveState;

const formatBattery = (power) => {
  if (!power || power.percent === null) return "Unavailable";
  const { percent, minutes, source } = power;
  if (source === "AC Power") return `${percent}% (AC power)`;
  if (minutes === null) return `${percent}% (estimating…)`;
  const estimate =
    minutes < 60
      ? `${minutes} min`
      : `${Math.floor(minutes / 60)}h ${minutes % 60}m`;
  return `${percent}% (ETA ${estimate})`;
};

export const render = ({ output, error }) => {
  if (error) return panel("System", []);
  if (!output) return null;
  const { power, swap, cpu, fans, accessories, disks } = output;
  return (
    <div>
      {panel("System", [
        ["Mac battery", formatBattery(power)],
        [
          "Swap used",
          Number.isFinite(swap) ? formatMemory(swap) : "Unavailable",
        ],
        [
          "CPU average",
          Number.isFinite(cpu) ? `${Math.round(cpu)} °C` : "Unavailable",
        ],
        ...fans.map((rpm, index) => [
          `Fan ${index + 1}`,
          Number.isFinite(rpm) ? `${Math.round(rpm)} RPM` : "Unavailable",
        ]),
      ])}
      {accessories?.length !== 0 &&
        panel("Bluetooth batteries", accessories ?? [])}
      {diskPanel(disks)}
    </div>
  );
};
