import { panel } from "../lib/desktop-status";
import {
  adaptiveCommand,
  adaptiveState,
  powerTick,
} from "../lib/power-refresh";

export const command = adaptiveCommand(
  `. "$HOME/.config/ubersicht-widgets/paths.sh" &&
    /bin/bash ./dirty-repos/status.sh "$CODE_DIR" "$CHEZMOI_DIR" "$EXCLUDED_REPO"`,
  120000,
);
export const refreshFrequency = powerTick;
export const updateState = adaptiveState;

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
          <span className="added">+{added}</span>{" "}
          <span className="removed">−{removed}</span>
        </span>
      ) : files !== "0" ? (
        `${files} ${files === "1" ? "file" : "files"}`
      ) : null;
    const value =
      ahead === "0" ? (
        changes
      ) : (
        <span
          title={`${ahead} ${ahead === "1" ? "commit" : "commits"} ahead of the last known upstream`}
        >
          {changes}
          {changes ? " " : ""}↑{ahead}
        </span>
      );
    rows.push([name, value]);
  }

  return panel("Git changes", rows);
};
