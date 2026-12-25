import { run } from "uebersicht";
import { panel, readOutput } from "./lib/desktop-status";

const paths = `. "$HOME/.config/ubersicht-widgets/paths.sh"`;
export const command = `${paths} && "$SING_BOX_STATUS" --json`;
export const refreshFrequency = 15000;

const modes = [
  ["teardown", "Off", "Stop sing-box and remove proxy routing"],
  ["normal", "Normal", "Restore selective routing"],
  ["travel-tcp", "Italy TCP", "Full tunnel via Italy · VLESS"],
  ["travel-udp", "Italy UDP", "Full tunnel via Italy · Hysteria2"],
];

export const className = `
  .modes {
    display: flex;
    margin: 4px -6px -2px;
  }
  button {
    flex: auto;
    padding: 3px 0;
    border: 0;
    border-radius: 4px;
    font: inherit;
    color: var(--secondary);
    background: transparent;
  }
  button:enabled { cursor: pointer; }
  button:enabled:hover {
    color: var(--foreground);
    background: color-mix(in srgb, var(--foreground) 8%, transparent);
  }
  button:focus-visible { outline: 2px solid var(--foreground); }
  button[aria-pressed="true"] {
    color: var(--foreground);
    font-weight: 600;
    text-decoration: underline;
    text-underline-offset: 4px;
  }
  button:disabled { opacity: 1; -webkit-text-fill-color: currentColor; }
`;

const switchMode = async (target, label, dispatch) => {
  dispatch({
    switching:
      target === "teardown"
        ? "Turning off sing-box…"
        : `Switching to ${label}…`,
  });
  let failed = false;
  try {
    await run(`(
      ${paths} &&
      export PATH="$HOME/.local/bin:/opt/homebrew/bin:$PATH" &&
      command -v kpxc-cli &&
      mise exec -- make -C "$CODE_DIR/proxies-cfg" ${target}
    ) >/dev/null 2>&1 || echo 'Switch failed' >&2`);
  } catch {
    failed = true;
  }
  const output = await run(command).catch(() => null);
  dispatch({ finished: true, failed, output, error: !output });
};

export const updateState = (event, state) => {
  if (event.switching)
    return { ...state, switching: event.switching, failed: false };
  if (state.switching && !event.finished) return state;
  return event;
};

export const render = (state, dispatch) => {
  if (!state.output && !state.error) return null;
  const { heading, rows } = readOutput(state) ?? {
    heading: "sing-box",
    rows: [],
  };
  const active = modes.find(([target]) => {
    if (target === "teardown") return heading === "sing-box · Off";
    return rows.some(
      ([, , tag]) => tag === (target === "normal" ? "direct" : target),
    );
  })?.[0];
  return (
    <div>
      {panel(<span role="status">{state.switching || heading}</span>, rows)}
      {active && (
        <div className="modes" role="group" aria-label="Routing mode">
          {modes.map(([target, label, title]) => (
            <button
              key={target}
              title={title}
              aria-pressed={target === active}
              disabled={Boolean(state.switching) || target === active}
              onClick={() => switchMode(target, label, dispatch)}
            >
              {label}
            </button>
          ))}
        </div>
      )}
      {state.failed && <div role="alert">Switch failed. Try again later.</div>}
    </div>
  );
};
