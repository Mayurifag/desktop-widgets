import { panel } from "../lib/desktop-status";
import { adaptiveCommand, adaptiveState } from "../lib/power-refresh";

const scan = adaptiveCommand(
  `. "$HOME/.config/ubersicht-widgets/paths.sh" &&
    /bin/bash ./dirty-repos/status.sh "$CODE_DIR" "$CHEZMOI_DIR" "$EXCLUDED_REPO"`,
  120000,
);
export const refreshFrequency = 30000;
export const updateState = adaptiveState;

export function command() {
  if (window.document.hidden || this.pending) return;
  this.pending = scan.call(this).finally(() => {
    this.pending = null;
  });
  return this.pending;
}

export function init(dispatch) {
  const { document } = window;
  const widget = document.getElementById(this.id);
  window.gitVisibility?.abort();
  const listener = new window.AbortController();
  window.gitVisibility = listener;
  const refresh = async () => {
    if (!widget.isConnected) return listener.abort();
    if (document.hidden || this.pending) return;
    this.lastRun = 0;
    const event = await this.command().then(
      (output) => ({ output }),
      (error) => ({ error }),
    );
    if (!listener.signal.aborted && widget.isConnected) dispatch(event);
  };
  document.addEventListener("visibilitychange", refresh, {
    signal: listener.signal,
  });
}

export const render = ({ output, error }) => {
  if (error) return <section>Git status unavailable</section>;
  if (!output) return null;

  const fields = output.split("\0");
  const rows = [];
  for (let i = 0; i + 4 < fields.length; i += 5) {
    const [name, added, removed, files, ahead] = fields.slice(i, i + 5);
    const changes =
      added === "unavailable" ? (
        added
      ) : added !== "0" || removed !== "0" ? (
        <span title={`${added} lines added, ${removed} lines removed`}>
          <span className="added">+{added}</span>
          {removed !== "0" && <span className="removed"> −{removed}</span>}
        </span>
      ) : files !== "0" ? (
        `${files} ${files === "1" ? "file" : "files"}`
      ) : null;
    const value =
      ahead === "0" ? (
        changes
      ) : changes ? (
        <span
          title={`${ahead} unpushed ${ahead === "1" ? "commit" : "commits"}`}
        >
          {changes} ↑{ahead}
        </span>
      ) : (
        `${ahead} unpushed`
      );
    rows.push([name, value]);
  }

  return panel("Git changes", rows);
};
