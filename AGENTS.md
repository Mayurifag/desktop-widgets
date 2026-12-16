# Übersicht widgets

Keep the macOS widgets here so a machine can install a pinned revision without publishing its settings.

- Ship only `widgets/`. Keep its layout: Übersicht derives CSS IDs from filenames and runs commands relative to
  the widget directory. Shared code in `lib/` can contain JSX even in `.js` files.
- Keep personal settings outside the archive in `~/.config/ubersicht-widgets/`. `cities.json` is an array of
  objects with `name`, numeric `latitude` and `longitude`, and an IANA `timeZone`. Open-Meteo receives the coordinates.
  `paths.sh` is a trusted shell file. Set `CODE_DIR`, `CHEZMOI_DIR`, `EXCLUDED_REPO` (basename), `SD_MOUNT`, and
  `SING_BOX_STATUS` (executable that accepts `--json`).
- Preserve the shared power and sensor caches. Separate polls increase battery use.
- With Node 26 and ShellCheck installed, run `npm ci --ignore-scripts` and `npm run lint`. Check workflow changes
  with `actionlint`. Verify runtime changes in Übersicht on macOS when possible.
