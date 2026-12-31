# Lumen

A free macOS menu-bar app for people with migraines and light sensitivity. Twelve display filters, from gentle blue-light reduction to FL-41 and narrow-band blue notches, in your menu bar. Open source, no license checks, no trial, no network access.

![Lumen demo switching presets from the menu bar](docs/demo.gif)

[MP4 version](docs/demo.mp4)

![platform](https://img.shields.io/badge/platform-macOS%2012%2B-blue)
![license](https://img.shields.io/badge/license-MIT-green)

## Download

[**Download Lumen.zip**](https://github.com/RichForget/lumen/releases/latest/download/Lumen.zip) — one universal build for Apple Silicon and Intel Macs, no build tools needed.

1. Unzip `Lumen.zip` and move `Lumen.app` to `/Applications`.
2. First launch: right-click `Lumen.app` → **Open** (the build is ad-hoc signed, not notarized).

## Features

- **12 built-in presets**: Migraine Precision, FL-41, Green Band, Notch 480, Low Blue, Sunset, Warm Rose, Evening, Reading, Gaming, Eye Comfort, E-Paper
- **Manual controls**: intensity, dimming, black point, contrast, gamma, color temperature (2700–6500 K), and per-channel R/G/B intensity
- **Display transfer-table filter** via `CGSetDisplayTransferByTable`; original display tables are saved to `~/Library/Application Support/Lumen/original_gamma.json` and restored automatically on quit or after a crash
- **Automatic schedule**: fixed hours or sunset-to-sunrise using approximate location
- **Global hotkey**: `Control + Shift + E` toggles the filter
- **Pause** for 15 minutes or 1 hour
- **Break reminders** (20/30/60 min) via system notifications
- **E-Paper** preset adds system grayscale (private `UniversalAccess` API, best-effort)
- **Keyboard backlight dimming** (private `KeyboardBrightnessClient` API, best-effort; no-op when unavailable)

All filter state and settings stay local in `UserDefaults` (`com.lumen.filter`).

## Requirements

- To run: macOS 12 or later (Apple Silicon or Intel)
- To build from source: Xcode Command Line Tools (or full Xcode) providing `swiftc`, `lipo`, and `codesign`

## Build and run

```sh
git clone https://github.com/RichForget/lumen.git lumen
cd lumen
make build      # builds universal build/Lumen.app (arm64 + x86_64, ad-hoc signed)
make test       # runs the self-test suite
make run        # opens build/Lumen.app
make install    # copies build/Lumen.app to /Applications
make package    # creates dist/Lumen-<version>.zip
```

`make` targets:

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

## Self-test

`--self-test` verifies:

- Blackbody (Kelvin) math against the reference constants and bounds
- All 12 preset tables are finite, in `0...1`, pairwise distinct, and match reference white points
- Live display path: capture → apply E-Paper → read back → restore original
- Popover UI: control counts, layout, non-blank render (saved to `$TMPDIR/lumen-popover-test.png`), and clicking E-Paper through the real action path

The live display portion is skipped automatically on headless machines (or CI) where no display transfer table can be captured. The UI portion only exercises the in-memory view controller and never toggles system grayscale during the test.

## How the filter works

For each display output value `i/255`, each channel is computed in this order:

1. `scale = 1 - (1 - channelFactor) * channelIntensity * intensity`
2. `v = (i/255) * scale * kelvinChannel`
3. `v *= 1 - dimming`
4. `v = 0.5 + (1 + contrast) * (v - 0.5)`
5. `v = blackPoint + (1 - blackPoint) * v`
6. clamp to `0...1`, `v = pow(v, gamma)`, clamp again

Kelvin uses the Tanner Helland approximation normalized to 6500 K. The `Migraine Precision` preset uses a melanopic display-primary model derived from a 380–780 nm sensitivity curve.

## Privacy

Lumen makes no network requests and collects no telemetry. Location permission is optional and used only on-device to compute sunset/sunrise times for the automatic schedule.

## Caveats

- E-Paper grayscale and keyboard backlight dimming rely on private Apple frameworks. They may break or no-op on future macOS releases, and they are not App Store compatible.
- The release is ad-hoc signed, not notarized. On first launch, Gatekeeper may require right-click → Open.

## Uninstall

Quit Lumen from the menu-bar popover, then remove:

```sh
rm -rf /Applications/Lumen.app
rm -rf "$HOME/Library/Application Support/Lumen"
defaults delete com.lumen.filter
```

## Support

If Lumen helps you, a star helps others find it. Issues and pull requests are welcome.

## License

[MIT](LICENSE)
