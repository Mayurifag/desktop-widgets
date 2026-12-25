# Desktop widgets

Build in `widgets/native/` on the computer that will run the widgets. The Makefile
uses the local CPU features and link-time optimization. The C program uses GLib
2.76 or later, GIO, Cairo, Pango, libcurl, libgit2, json-c and Git. Use GNU Make,
`pkg-config` and a C23 compiler. For `make check`, also install clang-format 19,
Clang and Cppcheck 2.17 or later. This checks formatting on all platforms and
analyzes the sources for the current platform.

## macOS

Use the Xcode Command Line Tools on Apple Silicon. Homebrew provides `pkgconf`,
`glib`, `cairo`, `pango`, `libgit2` and `json-c`. The app uses the system libcurl,
AppKit, IOKit and Core Services. It reads temperature and fan speed from the
Apple SMC. Sensor availability depends on the Mac model.

~~~sh
make
set -a
. "$HOME/.config/ubersicht-widgets/paths.sh"
set +a
./desktop-widgets
~~~

For the macOS login agent `local.desktop-widgets`, install the build in
`~/.local/libexec/`. The agent loads `paths.sh` before it starts the app.
To update a running installation:

~~~sh
install -m 700 desktop-widgets "$HOME/.local/libexec/local.desktop-widgets.new"
mv -f "$HOME/.local/libexec/local.desktop-widgets.new" "$HOME/.local/libexec/local.desktop-widgets"
launchctl kickstart -k "gui/$(id -u)/local.desktop-widgets"
~~~

## Linux

Use a Wayland compositor with layer-shell support. On Debian, the development
packages are `libglib2.0-dev`, `libcairo2-dev`, `libpango1.0-dev`,
`libcurl4-openssl-dev`, `libgit2-dev`, `libjson-c-dev`, `libgtk-3-dev`,
`libgtk-layer-shell-dev` and `libwayland-dev`. With Clang 19 and LLD, run
`make CC=clang LDFLAGS=-fuse-ld=lld`, then
`./desktop-widgets` in the desktop session. On Steam Deck, use Desktop Mode.

## Windows 11

Build inside an MSYS2 UCRT64 shell. Use `make` and the UCRT64 packages for
GCC, pkgconf, GLib, Cairo, Pango, curl, libgit2, json-c and ICU. Run `make`,
then `./desktop-widgets.exe`. Keep the UCRT64 `bin` directory and Git on `PATH`.
Launch in the signed-in user's desktop session.

## Layout on each computer

Save `~/.config/ubersicht-widgets/desktop.json` on each computer. On Windows,
use `.config\ubersicht-widgets\desktop.json` in your user profile. Restart the
app to load changes. Every key is optional. For example, on a second monitor:

~~~json
{
  "monitor": 2,
  "corner": "bottom-right",
  "inset": 24,
  "bottom": 32,
  "widgets": ["system", "weather", "repositories"],
  "intervals": {
    "repositories": { "ac": 60, "battery": 300 }
  }
}
~~~

- `monitor` starts at 1 in the order the desktop reports. Omit it to use the
  default display. The app also uses that display if the requested one is absent.
- `corner` anchors the column at `top-left` (default), `top-right`, `bottom-left`
  or `bottom-right`. `inset` is the distance from that side. The default margins
  in logical pixels are `inset: 20`, `top: 16` and `bottom: 20`.
- `widgets` lists the enabled widgets from top to bottom. Omit the key for the
  default order: `weather`, `nasdaq`, `system`, `processes`, `routing`, `repositories`.
  Omitted widgets do no work. An empty list exits the app.
- `intervals` overrides individual refresh times in whole seconds from 1 to 86400.
  Supply `ac`, `battery` or both. The weather interval controls requests to
  Open-Meteo. Clocks update each minute. Omit `nasdaq` from `intervals`.

If a setting is invalid, the app exits with an error. Start it from a terminal
to see the message.

## Data and controls

Keep personal settings outside this directory. The app reads
`~/.config/ubersicht-widgets/cities.json` and sends the coordinates to Open-Meteo
every 15 minutes by default while visible. Use an array of objects with
`name`, `latitude`, `longitude` and an IANA `timeZone`.

The Nasdaq panel counts down to the next regular U.S. stock market open or
close. The heading flags weekends, holidays and early closes in New York.
The panel uses recurring
[Nasdaq trading hours and holiday rules](https://www.nasdaq.com/market-activity/stock-market-holiday-schedule)
offline. It excludes extended hours, live halts and unscheduled closures.

Export the settings before launch:

- `CODE_DIR`: parent of the repositories, by default `~/Code`.
- `CHEZMOI_DIR`: by default `~/.local/share/chezmoi`. Set it to an empty string
  to skip the extra repository.
- `EXCLUDED_REPO`: repository name to skip.
- `SD_MOUNT`: optional SD card mount point.
- `SING_BOX_STATUS`: optional executable that returns the status card with `--json`.

The sing-box panel requires `proxies-cfg` in `CODE_DIR`. It uses the project's
status command on macOS and `jq` with the project's status filter on Linux and
Windows. Mode buttons run `mise exec -- make` in that repository. On macOS,
`kpxc-cli` must be on `PATH`.

Scroll to see panels that do not fit. Click **Git changes ↻** for a full scan.
By default, scans run every 30 seconds on AC and every two minutes on battery.
On macOS, file notifications limit most scans to changed repositories.
CPU and memory refresh every five seconds on AC and every minute on battery.
Sensors and disk space refresh every minute. The CPU temperature turns amber
when a fan spins. Disk rows show the available GB and the percentage free.
Routing refreshes every 15 seconds.

Automatic refreshes pause when macOS reports full coverage or display sleep.
Windows checks covering windows, display power and session lock. Wayland waits
for the compositor to request another frame. Coverage detection depends on the
compositor. Work already in progress can finish. On return, overdue panels refresh.

## Add a widget

Create `widgets/host.c` relative to this Makefile:

~~~c
#include "widget.h"

static void collect(Request *request) {
    row(request->rows, "Computer", NULL);
    row(request->rows, "Host", g_get_host_name());
}

Widget host_widget = {.id = "host", .ac = 3600, .battery = 3600, .collect = collect};
~~~

Add `WIDGET(host)` to `registry.def` where the widget should appear. Run `make`.
If `desktop.json` lists widgets, add `"host"` to that list on the computers
where you want it.

The worker calls `collect` once per refresh. Return no rows to hide the card.
Use `current(request)` between slow operations to stop when hidden. The default
renderer treats a null value as a heading. For controls, see `widgets/routing.c`.
Custom renderers run once to measure and again to draw. Keep data collection
and other side effects out of them.
