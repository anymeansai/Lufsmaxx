# LufsMaxx

Mastering limiter plug-in by AnyMeans. VST3 for macOS (Apple Silicon and Intel).

![LufsMaxx](docs/screenshots/main.png)

## Install

Downloads are on the repository's **Releases** page, under **Assets**. Every successful build replaces the release for the current version.

### macOS: installer

Download `LufsMaxx-<version>-macOS.pkg` and open it. It installs the VST3 (`LufsMaxx.vst3`) into `/Library/Audio/Plug-Ins/VST3/`. Then rescan plug-ins in your DAW and enter your licence key when LufsMaxx asks for it.

The installer and the plug-in are signed with AnyMeans' Developer ID (SELFIAT LLC) and notarised by Apple, so the installer opens with a double-click.

<!-- Windows (later): "### Windows: installer" for LufsMaxx-<version>-Windows-Setup.exe, as in Crème. -->
<!-- Audio Unit (later): add LufsMaxx.component and /Library/Audio/Plug-Ins/Components/ above. -->

### Manual install (macOS)

Download `LufsMaxx-VST3-macOS.zip`, unzip it, and copy `LufsMaxx.vst3` to `~/Library/Audio/Plug-Ins/VST3/` (or `/Library/Audio/Plug-Ins/VST3/` for all users).

Then rescan plug-ins in your DAW and enter your licence key when LufsMaxx asks for it.

The plug-in in the zip is signed with the same Developer ID. If the DAW still refuses to load a manually copied copy, clear the download flag once:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/LufsMaxx.vst3
```

## Controls

| Control | What it does |
|---|---|
| Gain | Drives the signal into the limiter (0 to 20 dB). |
| Output | Output ceiling (-20 to 0 dBFS). |
| Link | While on, dragging Gain moves Output the other way, for level-matched listening. |
| True Peak | Limits peaks between samples too. |
| Response | Fast (low): dense and loud. Slow (high): smooth and open. |
| Style | Open, Balanced, Tight, Hard: how slow the smoothing may get. |
| Lift | Raises quiet passages by up to the set amount (upward compression). |
| Soft Clip | Shapes peaks before the limiter. Mix and Low / Mid / High drive. |
| Punch | Adds transient energy where the limiter is working. |
| Stereo | Transient and Sustain independence: 0 % linked, 100 % independent. |
| DC Filter | Removes DC offset. |
| Delta | Plays only what the processing removes. |
| Bypass | Latency-compensated bypass. |
| View | The key beside About switches between the full window and the compact one. Every control is in both. |

The meters show input and output peaks, per-band reduction, a scrolling history, and
BS.1770 loudness (integrated, short-term, momentary) with maximum true peak.

## Build from source

Needs CMake 3.22+, Ninja and a C++20 compiler. JUCE 9.0.6 is fetched automatically.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

macOS universal: add `"-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"`. GitHub Actions builds,
signs (ad hoc), validates (pluginval), packages (zip and `.pkg` installer) and publishes the
Mac VST3 to the Releases page on every push to a `claude/**` branch, on `v*` tags and on
manual runs.

## Repository

| Folder | Contents |
|---|---|
| `dsp/` | The engine (no dependencies). Design: `docs/DESIGN.md`. |
| `plugin/` | JUCE plug-in: parameters, state, editor, licence activation. |
| `licence/` | Licence parsing and Ed25519 verification (AnyMeans Store). |
| `tests/` | Engine, module and licence tests. |
| `tools/` | `lufsmaxx-render`: offline renderer for any settings and tuning. |
| `measure/` | Test signal, measurement tools and the tuning fit (`measure/fit/FIT-REPORT.md`). |
| `third_party/` | Monocypher (Ed25519). |
