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

## Update check

At most once a day, a few seconds after you open the LufsMaxx window, the plug-in asks the
AnyMeans store whether a newer version is out. If one is, a small notice appears in the header:
**Download** opens it in your browser, **×** hides the notice (that version is not mentioned
again). Nothing shows when you are up to date (a notice already found keeps showing while you
are offline).

The notice prints the store's `message` when it sends one, else "LufsMaxx 0.10.2 is available".
There is room for about 26 characters in the full view: a longer message is cut with "…", so
put the news first. The compact view shows the message only if it has at most about 15
characters (for example "0.10.2 is out"), else "0.10.2 is available". The whole message (up to
120 characters) is always in the notice's hover help.

Privacy: the request carries only LufsMaxx's product ID (`/api/version?product=...`) and names
itself "LufsMaxx": no licence key, no computer ID, no LufsMaxx version, nothing about your
sessions. Like any web request, it shows the store your IP address and the standard headers
your system's web library adds (such as its language). The time of the last
check and a dismissed version are kept in `Settings.xml` in LufsMaxx's settings folder (macOS:
`~/Library/Application Support/Anymeans/LufsMaxx/`, Windows: `%APPDATA%\Anymeans\LufsMaxx\`).
To turn the check off, make that file hold
`<PROPERTIES><VALUE name="updateCheck" val="0"/></PROPERTIES>` (keep any other `VALUE` lines).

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

`-DLUFSMAXX_UPDATE_CHECK=OFF` builds without the update check; `-DLUFSMAXX_UPDATE_URL=http://127.0.0.1:8765`
points it at a local test server (plain http is accepted only for 127.0.0.1 and localhost). For
developers and CI, `LUFSMAXX_NO_UPDATE_CHECK=1` in the environment turns the check off for a run
(a DAW started from the Finder or the Start menu does not see shell variables, so this is not the
user's switch).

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
