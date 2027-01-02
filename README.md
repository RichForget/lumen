# Lumen

A free menu-bar/tray display filter for people with migraines and light sensitivity. Twelve display filters, from gentle blue-light reduction to FL-41 and narrow-band blue notches, on **Linux** and **macOS**. Open source, no license checks, no trial, no network access.

![Lumen demo switching presets from the menu bar](docs/demo.gif)

[MP4 version](docs/demo.mp4)

![platform](https://img.shields.io/badge/platform-Linux%20%7C%20macOS%2012%2B-blue)
![license](https://img.shields.io/badge/license-MIT-green)

## Features

- **12 built-in presets**: Migraine Precision, FL-41, Green Band, Notch 480, Low Blue, Sunset, Warm Rose, Evening, Reading, Gaming, Eye Comfort, E-Paper
- **Manual controls**: intensity, dimming, black point, contrast, gamma, color temperature (2700–6500 K), and per-channel R/G/B intensity
- **Display filter**: 256-entry transfer tables applied through hardware gamma ramps where available; on Hyprland, if Aquamarine rejects gamma control (for example no `gamma_size` property), Lumen applies the exact same tables through a `decoration:screen_shader` fragment shader, saving and restoring any previous shader
- **Automatic schedule**: fixed hours or sunset-to-sunrise using approximate location
- **Global hotkey**: `Control + Shift + E` toggles the filter
- **Pause** for 15 minutes or 1 hour
- **Break reminders** (20/30/60 min) via desktop notifications
- **E-Paper** preset adds system grayscale where the desktop supports it, plus a neutral transfer table
- **Keyboard backlight dimming** (best-effort; no-op when unavailable)
- **Accessible controls**: labelled sliders with formatted values, a visual-order Tab loop, and no mouse-only actions
- **Omarchy-native appearance**: follows the active Omarchy theme live (full `colors.toml` palette, `shell.toml` menu/control tokens, font base size, spacing scale, light/dark mode, and Hyprland's `decoration:rounding`), with a dark fallback when Omarchy is not present

All filter state and settings stay local.

## Linux

Lumen is a native Qt 6 application (tray icon + popover), with no Swift or Xcode requirement.

### Install a release

Prebuilt Linux release tarballs are published for `x86_64` and `aarch64`. Download `Lumen-linux-<arch>.tar.gz` from the [latest release](https://github.com/RichForget/lumen/releases/latest) and extract it:

```sh
sudo tar -C / --no-same-owner --no-overwrite-dir -xzf Lumen-linux-$(uname -m).tar.gz
```

Archive entries are owned by `root:root` and install under `/usr/local` (`/usr/local/bin/Lumen`, the desktop entry, the `lumen` icon, AppStream metadata, and docs), leaving distro-managed `/usr` untouched. Launch **Lumen** from your app launcher, or run `Lumen`.

For a per-user install without root:

```sh
make install PREFIX="$HOME/.local"
```

Make sure `$HOME/.local/bin` is in your `PATH`, and log out/in (or run `update-desktop-database ~/.local/share/applications`) so the launcher sees the desktop entry.

Runtime dependencies are Qt 6 (Core, Gui, Widgets, DBus, Network), plus the Wayland and/or X11 client libraries for the backends compiled in. The `qt6-wayland` platform plugin is recommended on Wayland; without it Qt falls back to XWayland for the window while the display backend still talks to the Wayland compositor directly. If Lumen was built with LayerShellQt (detected automatically for source builds), the tray popover is anchored with `zwlr_layer_shell_v1` and the binary links `libLayerShellQtInterface`; otherwise it falls back to a regular frameless 420×600 window that the compositor places. Release tarballs are built with `-DLUMEN_USE_LAYERSHELLQT=OFF` so they do not require that KDE library; build from source if you want the anchored popover on Hyprland/Sway.

### Build from source

Requirements: CMake ≥ 3.16, a C++20 compiler, pkg-config, Qt 6.2+, and the development files for Wayland and/or X11.

Debian/Ubuntu:

```sh
sudo apt-get install build-essential cmake pkg-config \
  qt6-base-dev qt6-base-dev-tools libwayland-dev libx11-dev libxrandr-dev
```

Arch:

```sh
sudo pacman -S --needed base-devel cmake pkgconf qt6-base wayland libx11 libxrandr
```

On other distributions install the equivalent Qt 6 Core/Gui/Widgets/DBus/Network development packages and `wayland-client`, `x11`, and `xrandr`. Wayland and X11 backends are each compiled only when their development files are present; Lumen still builds with one or neither (see `--diagnose`). CMake options `LUMEN_USE_WAYLAND`, `LUMEN_USE_X11`, and `LUMEN_USE_LAYERSHELLQT` can be turned `OFF` explicitly (for example `-DLUMEN_USE_LAYERSHELLQT=OFF` when building a portable package); pass them on the first `cmake -S . -B .build/linux` configure.

```sh
git clone https://github.com/RichForget/lumen.git lumen
cd lumen
make build      # CMake release build, binary at .build/linux/Lumen
make test       # self-test suite (offscreen Qt, isolated temp settings)
make run        # run the build
make install    # install under /usr/local (use PREFIX=$HOME/.local for per-user)
make package    # dist/Lumen-<version>-linux-<arch>.tar.gz
make clean
```

| Target | Description |
| --- | --- |
| `build` | Configure and compile with CMake into `.build/linux/Lumen` |
| `test` | Run `--self-test`; forces `QT_QPA_PLATFORM=offscreen` and temporary config/data dirs |
| `run` | Build and run |
| `package` | Build a portable copy (LayerShellQt off) and create `dist/Lumen-<version>-linux-<arch>.tar.gz` |
| `install` | `cmake --install` to `PREFIX` (default `/usr/local`) |
| `clean` | Remove `.build/`, `build/`, and `dist/` |

### Using Lumen on Linux

- **Tray icon**: left-click toggles the popover, right-click opens **Open Lumen** / **Quit Lumen**. On desktops without a StatusNotifier/AppIndicator host (for example GNOME without an extension), Lumen opens as a regular window instead, and closing it quits. Launching Lumen again raises the existing instance.
- **Global hotkey**: `Control+Shift+E` toggles the filter. On Wayland this uses the XDG Desktop Portal `GlobalShortcuts` interface, which may show a permission/binding dialog on first use. On X11 it grabs the key directly. If neither is available, the popover shows why and remains fully usable.
- **Startup**: `Lumen --hidden` starts in the background without opening the popover (useful for autostart).
- **Diagnostics**: `Lumen --diagnose` prints the session type and display-backend probe results without changing any display state.
- **Popover**: filter toggle, presets, all nine sliders, pause, schedule controls, break reminders, and quit. Tab and Shift+Tab wrap through every control in visual order; Escape closes the popover.

Settings and crash-recovery data use XDG directories:

| Path | Contents |
| --- | --- |
| `$XDG_CONFIG_HOME/Lumen/lumen.conf` | filter state and schedule/break settings (default `~/.config/Lumen/lumen.conf`) |
| `$XDG_DATA_HOME/Lumen/original_gamma.json` | X11 original CRTC tables while a filter is active, for crash recovery |
| `$XDG_DATA_HOME/Lumen/original_keyboard.json` | original keyboard backlight levels while dimmed |
| `$XDG_DATA_HOME/Lumen/original_hypr_shader.json` | previous Hyprland `decoration:screen_shader` while a Lumen shader (filter fallback or E-Paper grayscale) is active |
| `$XDG_DATA_HOME/Lumen/shaders/lumen-grayscale.glsl` | shader written by the E-Paper grayscale controller on Hyprland with native gamma |
| `$XDG_DATA_HOME/Lumen/shaders/lumen-filter-<hash>.glsl` | generated LUT shader for the Hyprland `decoration:screen_shader` filter fallback |
| `$XDG_DATA_HOME/Lumen/theme-icons/` | generated checkbox check marks (one per accent/foreground pair) |
| `$XDG_RUNTIME_DIR/Lumen/lumen.sock`, `lumen.lock` | single-instance control socket and lock |

`LUMEN_CONFIG_DIR`, `LUMEN_DATA_DIR`, and `LUMEN_RUNTIME_DIR` override these directories.

### Linux platform support

| Capability | Wayland with `zwlr_gamma_control_unstable_v1` | X11 (XRandR) | Wayland without gamma protocol (e.g. GNOME, KDE) |
| --- | --- | --- | --- |
| Display transfer-table filter | Yes, per output; on Hyprland, rejected gamma control falls back to `decoration:screen_shader` | Yes, per CRTC | **No**: compositor exposes no LUT API; Lumen explains this in the popover |
| Restore on quit | Compositor resets on control destroy/disconnect; Hyprland fallback restores the previous screen shader | Exact original ramps restored | n/a |
| Restore after crash | Automatic when the Wayland client disconnects; Hyprland fallback uses `original_hypr_shader.json` | Saved in `original_gamma.json`, restored next launch | n/a |
| System grayscale (E-Paper) | Included in the Hyprland fallback shader, or a separate Hyprland screen shader when native gamma is used | Best-effort; no-op unless the desktop exposes one | KWin effect attempted on KDE; best-effort |
| Keyboard backlight | sysfs `*::kbd_backlight`, if writable | same | same |
| Global hotkey | GlobalShortcuts portal | X11 key grab | Portal if available |
| Sunset schedule | GeoClue2 | GeoClue2 | GeoClue2 |
| Notifications | `org.freedesktop.Notifications`, tray fallback | same | same |

The Wayland gamma protocol is exposed by Hyprland and wlroots-based compositors (Sway, Wayfire, river, labwc, and others). Run `Lumen --diagnose` to see what your session provides. In a Hyprland session, `--diagnose` also probes a real `zwlr_gamma_control_v1` request against each output; if the compositor advertises the protocol but rejects the control (Hyprland/Aquamarine can log `Couldn't get the gamma_size prop`), Lumen switches to the `hyprland-shader` backend automatically the first time a filter is applied. Starting Lumen with the filter disabled does not request gamma control, so it does not disturb another gamma client.

**Hyprland shader fallback:** Hyprland 0.57+ uses Lua configuration, so Lumen drives `decoration:screen_shader` with `hyprctl eval 'hl.config({ decoration = { screen_shader = "…" } })'` and falls back to `hyprctl keyword` on older releases. The generated fragment shader embeds the full 256-entry R/G/B transfer tables (and luminance grayscale when E-Paper is active), so every preset and manual control works even when the output has no hardware gamma ramp. The shader file is versioned by content hash; the previous screen shader is saved in `original_hypr_shader.json` and restored when the filter is turned off, when Lumen exits cleanly, or on the next launch after a crash. While the filter runs, Lumen owns the single `decoration:screen_shader` slot, so an existing shader (for example hyprshade) is temporarily replaced and restored afterwards.

**Compositor exclusivity:** `zwlr_gamma_control_unstable_v1` gives one client exclusive gamma access per output and has no "read current table" request. When Lumen enables a filter it supersedes any other gamma client (for example `hyprsunset`/`gammastep`), and disabling Lumen restores the compositor's baseline, not that other client's tint. Re-enable the other client after turning Lumen off. X11 and macOS can read and restore the existing table instead.

**E-Paper grayscale:** on Hyprland, Lumen uses the single `decoration:screen_shader` slot; on the shader fallback it is combined into the same LUT shader, and on native gamma it is a separate shader. Any grayscale shader already configured there is saved and restored. On KDE it tries KWin's `grayscale` effect over D-Bus. On other desktops there is no portable grayscale API, so E-Paper still applies its neutral transfer table but leaves system colors unsaturated rather than fully gray.

**Omarchy theme:** Lumen reads `~/.local/state/omarchy/current/theme/colors.toml` and `shell.toml` on start and watches the theme symlinks/files for live updates, so switching themes or changing `omarchy display text size` restyles the popover and tray menu without a restart. Menu background/border, selected rows, control fills and borders, accent color, text scale, spacing, and corner radius all come from the active theme. With no Omarchy theme present it falls back to a dark palette with Omarchy's fallback yellow accent. The popover paints its own rounded, bordered surface, so the border and corners stay consistent on Wayland layer-shell and plain X11 windows.

**Keyboard backlight:** `/sys/class/leds/*::kbd_backlight/brightness` is often root-owned. Lumen treats it as best-effort: if the file is not writable, everything else still works. To grant write access on a typical system:

```sh
# /etc/udev/rules.d/99-lumen-kbd-backlight.rules
ACTION=="add", SUBSYSTEM=="leds", KERNEL=="*::kbd_backlight", RUN+="/usr/bin/chgrp video /sys/class/leds/%k/brightness", RUN+="/usr/bin/chmod g+w /sys/class/leds/%k/brightness"
```

Then reload udev rules, replug or reboot, and add your user to the `video` group.

**Location:** the sunset schedule asks GeoClue2 for city-level accuracy only. If GeoClue2 is unavailable or permission is denied, the popover reports it and the schedule falls back to the saved on/off state. Coordinates are never written to disk.

### Linux self-test

`make test` runs the self-test suite with the Qt offscreen platform and temporary XDG directories, so it never reads or writes your real settings and never changes your display:

- blackbody (Kelvin) math against reference constants and bounds
- all 12 preset tables: finite, in `0...1`, pairwise distinct, reference white points
- filter-state formatting, JSON round-trip, and wrong-typed/corrupt field handling
- 256→1024 ramp resampling and endpoints
- NOAA sunset/sunrise plausibility (Greenwich, New York summer, Tokyo across UTC midnight) and polar-day handling
- crash-store validation (malformed JSON, wrong lengths, out-of-range/fractional entries)
- keyboard dimmer against a fake sysfs tree, including crash recovery
- schedule boundaries, sunset-mode boundaries, manual/preset override, pause expiry, toggle semantics, and break-reminder timing
- settings persistence across controller instances
- Omarchy theme parsing (`colors.toml` quoted/bare/comments, `shell.toml` menu/control tokens, aliases, light/dark mode), alpha/border-width resolution, palette/stylesheet substitution, live file-watch reload, font/spacing scaling, and Hyprland rounding via `hyprctl` plus the `configreloaded` event socket
- Hyprland screen-shader plumbing with a fake `hyprctl`: Lua `eval` (0.57+), legacy `keyword` fallback, failure reporting, LUT/grayscale shader generation, previous-shader preservation, user-switch restore guard, crash recovery, and direct fallback selection when Wayland gamma is unavailable
- popover control counts, layout height, 420×600 size, 30-control Tab loop, accessibility role/value interface, non-blank PNG render (unique temp filename), and real button/slider/toggle/schedule action paths

Live display apply/restore is opt-in because a running desktop may have another gamma client active:

```sh
LUMEN_LIVE_TEST=1 make test
```

That test applies the E-Paper table to every available output and restores it before exiting. It is safe in CI or a throwaway session; on a real desktop expect a brief tint. Headless outputs that advertise the protocol but have no hardware LUT report `SKIP` instead of failing.

Two environment overrides help diagnose the tray UI: `LUMEN_FORCE_TRAY=1` uses the tray popover path even without a StatusNotifier host, and `LUMEN_NO_LAYER_SHELL=1` disables the LayerShellQt anchor so you can inspect the frameless-window fallback.

Uninstall on Linux:

```sh
rm -rf "$HOME/.config/Lumen" "$HOME/.local/share/Lumen" "$HOME/.cache/Lumen"
rm -f "$HOME/.local/bin/Lumen" "$HOME/.local/share/applications/lumen.desktop"
rm -f "$HOME/.local/share/icons/hicolor/scalable/apps/lumen.svg"
rm -f "$HOME/.local/share/metainfo/com.lumen.filter.metainfo.xml"
# If installed system-wide, remove the matching files under /usr/local (or /usr).
```

## macOS

The macOS app remains a single Swift file and an ad-hoc signed universal `.app`.

### Download

[**Download Lumen.zip**](https://github.com/RichForget/lumen/releases/latest/download/Lumen.zip) — one universal build for Apple Silicon and Intel Macs, no build tools needed.

1. Unzip `Lumen.zip` and move `Lumen.app` to `/Applications`.
2. First launch: right-click `Lumen.app` → **Open** (the build is ad-hoc signed, not notarized).

### Requirements

- To run: macOS 12 or later (Apple Silicon or Intel)
- To build from source: Xcode Command Line Tools (or full Xcode) providing `swiftc`, `lipo`, and `codesign`

### Build and run

```sh
git clone https://github.com/RichForget/lumen.git lumen
cd lumen
make build      # builds universal build/Lumen.app (arm64 + x86_64, ad-hoc signed)
make test       # runs the self-test suite
make run        # opens build/Lumen.app
make install    # copies build/Lumen.app to /Applications
make package    # creates dist/Lumen-<version>.zip
```

| Target | Description |
| --- | --- |
| `build` | Compile `Sources/Lumen/main.swift` for `arm64` + `x86_64` and assemble `build/Lumen.app` |
| `test` | Run `--self-test` (math, presets, display gamma round-trip, popover UI) |
| `run` | Build and open the app |
| `package` | Build and zip the app for distribution |
| `install` | Build and copy to `/Applications` |
| `icon` | Regenerate `Resources/AppIcon.icns` from `scripts/make_icon.swift` |
| `clean` | Remove `.build/`, `build/`, and `dist/` |

The build is universal by default. For a faster native-only build on your machine, run `make ARCHS=$(uname -m) build`. Set `MACOS_MIN=12.0` to override the deployment target.

macOS original display tables are saved to `~/Library/Application Support/Lumen/original_gamma.json` and restored automatically on quit or after a crash. Settings and filter state live in `UserDefaults` (`com.lumen.filter`).

## How the filter works

For each display output value `i/255`, each channel is computed in this order:

1. `scale = 1 - (1 - channelFactor) * channelIntensity * intensity`
2. `v = (i/255) * scale * kelvinChannel`
3. `v *= 1 - dimming`
4. `v = 0.5 + (1 + contrast) * (v - 0.5)`
5. `v = blackPoint + (1 - blackPoint) * v`
6. clamp to `0...1`, `v = pow(v, gamma)`, clamp again

Kelvin uses the Tanner Helland approximation normalized to 6500 K. The `Migraine Precision` preset uses a melanopic display-primary model derived from a 380–780 nm sensitivity curve. The Linux and macOS implementations share the same constants, preset table, and transfer-table math; the self-tests check both against the same reference white points.

## Privacy

Lumen makes no network requests and collects no telemetry. Location permission is optional and used only on-device to compute sunset/sunrise times for the automatic schedule.

## Caveats

- **E-Paper grayscale and keyboard backlight dimming** rely on platform-specific hooks. On macOS they use private Apple frameworks (`UniversalAccess`, `KeyboardBrightnessClient`) and are best-effort. On Linux grayscale uses a Hyprland screen shader or KWin effect where available, and keyboard dimming uses sysfs where writable. They may no-op; the rest of the app still works.
- **Wayland display filtering** requires a compositor that exposes `zwlr_gamma_control_unstable_v1`, or a Hyprland session for the `decoration:screen_shader` fallback. GNOME and KDE Wayland do not expose a portable gamma-ramp API, so Lumen cannot filter the display there; it reports the limitation in the popover and keeps scheduling, reminders, and settings working. On Hyprland, the fallback occupies the single `decoration:screen_shader` slot while active and restores any previous shader when disabled.
- **macOS release** is ad-hoc signed, not notarized. On first launch, Gatekeeper may require right-click → Open.
- **Global hotkey** on Wayland uses the desktop portal; if the portal is missing or the user cancels the binding, use the tray icon/window instead.
- **Break reminders** need a notification daemon or a tray host that supports balloons.

## Support

If Lumen helps you, a star helps others find it. Issues and pull requests are welcome.

## License

[MIT](LICENSE)
