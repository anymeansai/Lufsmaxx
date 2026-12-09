# LufsMaxx

Mastering limiter plug-in by AnyMeans Audio. VST3 for macOS (Apple Silicon and Intel).

![LufsMaxx](docs/screenshots/main.png)

## Install

Downloads are on [anymeansaudio.com](https://anymeansaudio.com). Builds of this repository are also on its **Releases** page, under **Assets**: every successful build replaces the release for the current version.

### macOS: installer

Download `LufsMaxx-<version>-macOS.pkg` and open it. It installs the VST3 (`LufsMaxx.vst3`) into `/Library/Audio/Plug-Ins/VST3/`. Then rescan plug-ins in your DAW and enter your licence key when LufsMaxx asks for it.

The installer and the plug-in are signed with our Apple Developer ID and notarised by Apple, so the installer opens with a double-click. Before it installs, it shows the licence agreement (you must agree to it) and the privacy policy.

<!-- Windows (later): "### Windows: installer" for LufsMaxx-<version>-Windows-Setup.exe, as in Crème. -->
<!-- Audio Unit (later): add LufsMaxx.component and /Library/Audio/Plug-Ins/Components/ above. -->

### Manual install (macOS)

Download `LufsMaxx-VST3-macOS.zip`, unzip it, and copy `LufsMaxx.vst3` to `~/Library/Audio/Plug-Ins/VST3/` (or `/Library/Audio/Plug-Ins/VST3/` for all users). The zip also holds the licence agreement (`EULA.html`), the privacy policy (`PRIVACY.html`) and the third-party notices.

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
| View | The key beside the gear key (About and settings) switches between the full window and the compact one. Every control is in both. |

The meters show input and output peaks, per-band reduction, a scrolling history, and
BS.1770 loudness (integrated, short-term, momentary) with maximum true peak.

When a newer version is out, a small notice in the header offers **Download**; **×** hides it for that version.

## Privacy

At most once a day, a few seconds after you open its window, LufsMaxx asks the AnyMeans Audio
store whether a newer version is out. The request sends only LufsMaxx's product ID and the name
LufsMaxx: no licence key and no computer ID. Like any web request, it also shows the store your
IP address and the standard headers your system adds (such as your language setting). To turn
it off, click the gear key in the header (**About and settings**, left of **Bypass**) and switch
off **Check for updates** under **Settings**. The user settings file
(`~/Library/Application Support/Anymeans/LufsMaxx/Settings.xml` on macOS) keeps that choice, the
time of the last check, the store's last reply and the versions you dismissed. Activation sends
your licence key and a computer ID. Full policy: [legal/PRIVACY.md](legal/PRIVACY.md).

## Build from source

Needs CMake 3.22+, Ninja and a C++20 compiler. JUCE 9.0.6 is fetched automatically.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

macOS universal: add `"-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"`. GitHub Actions builds,
signs (Developer ID when the signing secrets are set, else ad hoc), validates (pluginval),
packages (zip and `.pkg` installer with the licence and privacy pages) and publishes the Mac
VST3 to the Releases page on every push to a `claude/**` branch, on `v*` tags and on manual
runs.

`-DLUFSMAXX_UPDATE_CHECK=OFF` builds without the update check. `-DLUFSMAXX_STORE_URL=http://127.0.0.1:8765`
moves licence activation and the update check to a local test server (default
`https://store.anymeansaudio.com`; plain http is accepted only for 127.0.0.1 and localhost, and
any other value that is not `https://<host>` stops the configure step). For developers and CI,
`LUFSMAXX_NO_UPDATE_CHECK=1` in the environment turns the check off for a run (a DAW started from
the Finder or the Start menu does not see shell variables, so this is not the user's switch: that
is **Check for updates** in **About and settings**).

## Repository

| Folder | Contents |
|---|---|
| `dsp/` | The engine (no dependencies). Design: `docs/DESIGN.md`. |
| `plugin/` | JUCE plug-in: parameters, state, editor, licence activation. |
| `licence/` | Licence parsing and Ed25519 verification (AnyMeans Audio store). |
| `tests/` | Engine, module and licence tests. |
| `tools/` | `lufsmaxx-render`: offline renderer for any settings and tuning. `legal_texts.py`: renders and checks the licence texts for the installer (tests in `legal_texts_test.py`). `check_repo_names.sh`: CI check that the old store address and company name stay out. |
| `measure/` | Test signal, measurement tools and the tuning fit (`measure/fit/FIT-REPORT.md`). |
| `third_party/` | Monocypher (Ed25519). |
| `legal/` | EULA, privacy policy, third-party notices. |

## Licence

LufsMaxx is proprietary software. Copyright © 2026 AnyMeans Audio. All rights reserved.
See [LICENSE](LICENSE). Use of the plug-in is governed by the licence agreement in
[legal/EULA.md](legal/EULA.md); the privacy policy is in [legal/PRIVACY.md](legal/PRIVACY.md).
Third-party components keep their own licences: see
[legal/THIRD-PARTY-NOTICES.txt](legal/THIRD-PARTY-NOTICES.txt).
