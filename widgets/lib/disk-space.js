import { run } from "uebersicht";
import { panel } from "./desktop-status";
import { GB } from "./mac-sensors";

const warningThresholdBytes = 25 * 1024 ** 3;

const command = `
  LC_ALL=C /bin/df -Pk "$HOME"
  if [ -f "$HOME/.config/ubersicht-widgets/paths.sh" ]; then
    . "$HOME/.config/ubersicht-widgets/paths.sh"
    LC_ALL=C /bin/df -Pk "$SD_MOUNT" 2>/dev/null |
      mount="$SD_MOUNT" /usr/bin/awk '{
        path = $0
        sub(/^[^%]*%[[:space:]]+/, "", path)
        if (path == ENVIRON["mount"]) print
      }'
  fi
`;

let diskSample;
export const readDiskSpace = () => {
  const now = Date.now();
  if (!diskSample || now >= diskSample.expires) {
    diskSample = {
      expires: now + 60000,
      result: run(command).catch(() => null),
    };
  }
  return diskSample.result;
};

const parseVolume = (row) => {
  const [, capacity, , available] = row?.trim().split(/\s+/) ?? [];
  if (!/^\d+$/.test(capacity) || !/^\d+$/.test(available)) return null;
  return {
    free: Number(available) * 1024,
    total: Number(capacity) * 1024,
  };
};

const formatSpace = ({ free, total }) =>
  `${(free / GB).toFixed(1)} / ${(total / GB).toFixed(1)} GB free`;

export const diskPanel = (output) => {
  if (!output) return panel("Disk space", []);
  const [, mac, sd] = output.split("\n");
  const macSpace = parseVolume(mac);
  const sdSpace = parseVolume(sd);
  return panel(
    macSpace?.free < warningThresholdBytes ? "Low disk space" : "Disk space",
    [
      ["Mac", macSpace ? formatSpace(macSpace) : "Unavailable"],
      ["SD card", sdSpace ? formatSpace(sdSpace) : "Not mounted"],
    ],
  );
};
