import { run } from "uebersicht";
import { panel } from "./lib/desktop-status";
import { formatMemory, GiB, readSensors } from "./lib/mac-sensors";
import { adaptiveCommand, adaptiveState, powerTick } from "./lib/power-refresh";

export const command = adaptiveCommand(async () => {
  const processes = run(
    "LC_ALL=en_US.UTF-8 /bin/ps -A -o pid=,pcpu=,comm=",
  ).then(parseProcesses);
  const [sample, rows, memory] = await Promise.all([
    readSensors(),
    processes,
    readMemory(processes),
  ]);
  return {
    cpu: sample?.cpu_active_ratio,
    used: sample?.memory?.ram_usage,
    total: sample?.memory?.ram_total,
    cpuPrograms: rankPrograms(rows, (row) => row.cpu),
    memory,
  };
}, 60000);
export const refreshFrequency = powerTick;
export const updateState = adaptiveState;

const parseProcesses = (output) =>
  output.split("\n").flatMap((line) => {
    const row = line.match(/^\s*(\d+)\s+(\d+(?:\.\d+)?)\s+(.+)$/);
    if (!row) return [];
    const [, pid, cpu, executable] = row;
    return [{ pid, cpu: Number(cpu), ...identifyProgram(executable) }];
  });

const programName = (path) => {
  const bundle = path.match(
    /^(.*?(?:\.app|\.AppBundle\/[^/]+))\/Contents\//,
  )?.[1];
  const basename = path.split("/").pop();
  const name = bundle
    ? bundle
        .split("/")
        .pop()
        .replace(/\.app$/, "")
    : basename;
  if (
    /^(steam_osx|steamwebhelper)$/i.test(basename) ||
    /^Steam(?: Helper)?$/.test(name)
  )
    return "Steam";
  if (/^opencode(?:\.exe|-pty)?$/i.test(name)) return "OpenCode";
  if (/^iTermServer(?:-[\d.]+)?$/.test(name)) return "iTerm";
  if (/^(?:org\.pqrs\.)?Karabiner-/.test(name)) return "Karabiner-Elements";
  if (/^python(?:\d+(?:\.\d+)?)?$/i.test(name)) return "Python";
  return name;
};

const identifyProgram = (executable) => {
  const path = executable
    .normalize()
    .replace(/^\/System\/(?:Volumes\/Preboot\/)?Cryptexes\/App(?=\/)/, "")
    .replace(/^\(([^/]+)\)$/, "$1")
    .replace(/^-(?=(?:zsh|bash|sh)$)/, "");
  const macOS =
    /^(?:\/System\/(?!Applications\/)|\/(?:usr\/)?s?bin\/|\/usr\/libexec\/|\/Library\/Apple\/System\/)/.test(
      path,
    ) || /^(?:autofsd|automountd|cloudphotod|trustevaluationagent)$/.test(path);
  return { name: programName(path), macOS };
};

const rankPrograms = (processes, measure) => {
  const programs = new Map();
  for (const row of processes) {
    const usage = measure(row);
    if (!Number.isFinite(usage)) continue;
    const { name } = row;
    if (!programs.has(name)) programs.set(name, { name, usage: 0, count: 0 });

    const program = programs.get(name);
    program.usage += usage;
    program.count += 1;
  }
  return [...programs.values()]
    .filter(({ usage }) => usage > 0)
    .sort((a, b) => b.usage - a.usage || a.name.localeCompare(b.name))
    .slice(0, 5);
};

const topSizeInBytes = (size) => {
  const match = size?.match(/^(\d+(?:\.\d+)?)([BKMGTP])[+-]?$/);
  if (!match) return undefined;
  return Number(match[1]) * 1024 ** "BKMGTP".indexOf(match[2]);
};

const summarizeMemory = ([processes, output]) => {
  const footprints = new Map();
  for (const line of output.split("\n")) {
    const row = line.match(/^\s*(\d+)\s+(\S+)\s*$/);
    if (!row) continue;
    const size = topSizeInBytes(row[2]);
    if (size !== undefined) footprints.set(row[1], size);
  }
  if (!footprints.size) return null;

  return rankPrograms(processes, ({ pid, macOS }) =>
    macOS ? undefined : footprints.get(pid),
  );
};

let memorySample;
const readMemory = (processes) => {
  const now = Date.now();
  if (!memorySample || now >= memorySample.expires) {
    memorySample = {
      expires: now + 30000,
      result: Promise.all([
        processes,
        run("LC_ALL=C /usr/bin/top -F -l 1 -stats pid,mem"),
      ])
        .then(summarizeMemory)
        .catch(() => null),
    };
  }
  return memorySample.result;
};

const programRows = (programs, format) =>
  programs.map(({ name, count, usage }) => [
    name,
    format(usage),
    `${name} (${count} ${count === 1 ? "process" : "processes"})`,
  ]);

export const render = ({ output, error }) => {
  if (error) return <section>Process stats unavailable</section>;
  if (!output) return null;
  const { cpu, used, total, cpuPrograms, memory } = output;

  return (
    <div>
      {panel(
        Number.isFinite(cpu)
          ? `Top CPU · ${(cpu * 100).toFixed(1)}% used`
          : "Top CPU",
        programRows(cpuPrograms, (usage) => `${usage.toFixed(1)}%`),
        {
          title:
            "Total: active time across all cores. Per program: 100% is one logical core.",
          empty: "None reported",
        },
      )}
      {panel(
        Number.isFinite(used) && total > 0
          ? `Top RAM · ${(used / GiB).toFixed(1)} / ${total / GiB} GiB`
          : "Top RAM",
        programRows(memory ?? [], formatMemory),
        {
          title:
            "Physical memory used / installed. Top apps and other non-system processes by memory footprint.",
          empty: memory ? "None reported" : "RAM breakdown unavailable",
        },
      )}
    </div>
  );
};
