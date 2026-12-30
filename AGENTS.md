# Übersicht widgets

These widgets put local time and weather for selected cities, Mac and accessory battery levels, disk space,
system sensors, and the top CPU and memory users on the macOS desktop. They also show sing-box status,
uncommitted changes, and commits ahead of upstream. Users can spot low batteries, busy apps, and work to push
without opening several apps or checking each repository.

Keep the widgets here so a machine can install a pinned revision without publishing its settings.

- Ship only `widgets/`. Keep its layout: Übersicht derives CSS IDs from filenames and runs commands relative to
  the widget directory. Shared code in `lib/` can contain JSX even in `.js` files.
- Keep personal settings outside the archive in `~/.config/ubersicht-widgets/`. `cities.json` is an array of
  objects with `name`, numeric `latitude` and `longitude`, and an IANA `timeZone`. Open-Meteo receives the coordinates.
  `paths.sh` is a trusted shell file. Set `CODE_DIR`, `CHEZMOI_DIR`, `EXCLUDED_REPO` (basename), `SD_MOUNT`, and
  `SING_BOX_STATUS` (executable that accepts `--json`).
- Preserve the shared power and sensor caches. Separate polls increase battery use.
- With Node 26 and ShellCheck installed, run `npm ci --ignore-scripts` and `npm run lint`. Check workflow changes
  with `actionlint`. Verify runtime changes in Übersicht on macOS when possible.

## Dotfiles

For widget changes, follow `~/airules/chezmoi.md`. Update the affected dotfiles
and verify the running widgets.

- Übersicht: update the archive URL, checksum and affected file pins in
  `.chezmoiexternals/ubersicht-widgets.toml.tmpl`. Apply the affected widgets
  and settings.
- Native widgets on macOS: check
  `Library/private_LaunchAgents/local.desktop-widgets.plist.tmpl` and the
  settings in `dot_config/private_ubersicht-widgets/`. Follow
  `widgets/native/BUILD.md` to install and reload.
