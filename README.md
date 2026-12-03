# LufsMaxx

Mastering limiter plug-in by AnyMeans Audio. VST3 for macOS (Apple Silicon and Intel).

![LufsMaxx](docs/screenshots/main.png)

## Install (macOS)

1. Download `LufsMaxx-macOS-VST3.zip` from the latest successful **Build** run under the
   repository's Actions tab (artifact `LufsMaxx-macOS-VST3`). Unzip it.
2. Copy `LufsMaxx.vst3` to `/Library/Audio/Plug-Ins/VST3/`.
3. In Terminal: `xattr -dr com.apple.quarantine /Library/Audio/Plug-Ins/VST3/LufsMaxx.vst3`
4. Restart the DAW and rescan plug-ins. Enter your licence key when asked.

## Controls

| Control | What it does |
|---|---|
| Gain | Drives the signal into the limiter (0 to 20 dB). |
| Output | Output ceiling (-20 to 0 dBFS). |
| Link | While on, dragging Gain moves Output the other way, for level-matched listening. |
| True Peak | Limits peaks between samples too. |
| Character | Low: fast and loud. High: slow and smooth. |
| Style | Open, Balanced, Tight, Hard: how slow the smoothing may get. |
| Lift | Raises quiet passages by up to the set amount (upward compression). |
| Soft Clip | Shapes peaks before the limiter. Mix and Low / Mid / High drive. |
| Punch | Adds transient energy where the limiter is working. |
| Stereo | Transient and Sustain independence: 0 % linked, 100 % independent. |
| DC Filter | Removes DC offset. |
| Delta | Plays only what the processing removes. |
| Bypass | Latency-compensated bypass. |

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
signs (ad hoc), validates (pluginval) and zips the Mac VST3 on every commit whose message
contains `[mac]`, and on `v*` tags.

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
