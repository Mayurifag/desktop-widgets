import { run } from "uebersicht";
import { panel } from "./lib/desktop-status";
import { diskPanel, readDiskSpace } from "./lib/disk-space";
import { formatMemory, readSensors } from "./lib/mac-sensors";
import { adaptiveCommand, adaptiveState, powerTick } from "./lib/power-refresh";

export function init(dispatch) {
  const { document } = window;
  const widget = document.getElementById(this.id);
  window.accessoryVisibility?.abort();
  const listener = new window.AbortController();
  window.accessoryVisibility = listener;
  let timer;
  let pending = false;
  const refresh = async () => {
    window.clearTimeout(timer);
    if (!widget.isConnected) return listener.abort();
    if (document.hidden) return;
    timer = window.setTimeout(refresh, 30000);
    if (pending) return;
    pending = true;
    const accessories = await run(
      "/usr/bin/osascript -l JavaScript ./desktop-status/accessories.jxa",
    )
      .then(JSON.parse)
      .catch(() => null);
    pending = false;
    if (!listener.signal.aborted && widget.isConnected)
      dispatch({ accessories });
  };
  listener.signal.addEventListener("abort", () => window.clearTimeout(timer));
  document.addEventListener("visibilitychange", refresh, {
    signal: listener.signal,
  });
  return refresh();
}

export const command = adaptiveCommand(async (power) => {
  const [sample, disks] = await Promise.all([readSensors(), readDiskSpace()]);
  return {
    power,
    swap: sample?.memory?.swap_usage,
    cpu: sample?.temp?.cpu_temp_avg,
    fans: (sample?.fans ?? []).map((fan) => fan.rpm),
    disks,
  };
}, 60000);
export const refreshFrequency = powerTick;
export const updateState = (event, state) => {
  if ("accessories" in event)
    return { ...state, accessories: event.accessories };
  const system = adaptiveState(event);
  return system ? { ...state, ...system } : state;
};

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

export const render = ({ output, error, accessories = [] }) => {
  if (error) return panel("System", []);
  if (!output) return null;
  const { power, swap, cpu, fans, disks } = output;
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
