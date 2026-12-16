import { panel, readOutput } from "./lib/desktop-status";

export const command = `. "$HOME/.config/ubersicht-widgets/paths.sh" &&
  "$SING_BOX_STATUS" --json`;
export const refreshFrequency = 15000;

export const render = (state) => {
  if (!state.output && !state.error) return null;
  const status = readOutput(state);
  return status ? panel(status.heading, status.rows) : panel("sing-box", []);
};
