# Ember: the AnyMeans plug-in look

Ember is the look shared by the AnyMeans plug-ins. LufsMaxx is the first plug-in built with it.

## The look in five rules

1. The chassis is near-black anodised metal. It carries no colour.
2. Colour appears only as light: LED rings, lamps, screens. The ramp runs magenta → coral → orange
   → amber → pale yellow (`ember::heat`).
3. Knobs are dark with a machined collar and a ring of LED segments that shows the value.
4. Screens are glass: a pixel grid, a sheen, a vignette, and text that glows.
5. Labels are Space Grotesk in capitals. Every number is DM Mono.
   The update notice is a sentence, so it is in mixed case (as preset names are); its version
   number is still DM Mono, in the store's message as in the built line.

## Where the code is

| File | What it holds |
| --- | --- |
| `plugin/src/ui/Ember.h/.cpp` | The theme itself: palette, fonts, chassis, keys, knobs, LED rings, faders, glass. Nothing in it knows about LufsMaxx. |
| `plugin/src/ui/Style.h/.cpp` | The colours and fonts dialogs use (licence screens, About), mapped onto Ember. Also tells Ember where the font files are. |
| `plugin/src/ui/Controls.h/.cpp` | Controls attached to parameters: knobs, the fader, keys, selectors, the preset display, menus, tooltips. |
| `plugin/src/ui/Meters.h/.cpp` | The screens: `MainScreen` (full view: loudness, history, multiband), `LoudnessScreen` and `BandMeters` (compact view), and `MeterStrip` (GR, in, out), which has a full and a compact layout. |
| `plugin/src/PluginEditor.cpp` | The layout of both views: full 1120 × 720 and compact 780 × 256 base units, each scaled as a whole from 75 % to 200 %. The view key in the header switches; the view is saved with the session. While an overlay (the licence screen) is up, the full view is shown. |

To use Ember in another plug-in: copy `Ember.h`, `Ember.cpp` and the six font files, then define
`ember::fontSources()` (see `Style.cpp`).

## What is built, what is not

Built: the full view, the compact view, tooltips, the preset menu, the save / rename / delete
dialogs, About, the licence screens, the update notice.

Dropped by the owner: the expanded multiband view that `UI-LAYOUT.md` describes.
`UI-SPEC.md` and `UI-LAYOUT.md` describe the earlier layout; where they differ from the code in
either view, the code is the current design.

## The two views

- The view key in the header switches between full and compact. The view and the size are saved
  with the session; sessions from before the view existed open in the full view.
- A switch keeps the zoom (the same percentage), unless the other view would not fit on the
  screen at it: then it takes the largest zoom that fits, never below 75 %, leaving 100 pixels for
  the host's window frame and title. The full view is about 2.8 times as tall as the compact one.
  A fitted zoom is not a choice: the next switch goes back to the zoom the user chose. In the
  Standalone app a switch also moves the window back inside the screen.
- While an overlay (the licence screen) is up, the full view is shown, fitted to the screen in
  the same way; the chosen view and its zoom come back when the overlay goes.
- A host undo or A/B compare that restores the plug-in state also restores the view and size
  saved with it. A state without a size of that view's shape (an older session, or one saved
  before the editor was first opened) keeps the zoom in use, fitted to the screen. A restore that
  changes the view waits while a prompt (save, rename, delete) is open, so the prompt is not
  dropped unanswered; it closes the About panel, the preset menu and a value being typed.
- The Output fader's cap follows the pointer: a drag over the fader's length sweeps its range,
  in both views.
- The keys with a lamp (Delta, DC Filter, Gain Match, True Peak) have it in both views. In the
  compact view's narrower keys the lamp sits 3.5 units from the name instead of 7, and key names
  are set a little tighter (tracking 0.08). Stereo Link is a plain key in both views.
- The full view's Peak Labels key is not saved; it keeps its setting across view switches while
  the editor is open.
- A notice that a newer version is out sits in the header of both views where the company name
  is printed (full: 140, 0, 258 × 40; compact: 98, 0, 178 × 32), and the company name is left out
  while it shows: a lit lamp, one line of text in the key captions' tone, Download and ×. Download
  and × stand 4 apart, as the preset keys do, and 14 (compact: 12) from the preset keys, so the
  two groups read apart. Its text area is 127 units wide in the full view (9 pt: about 26
  characters) and 69 in the compact one (7.75 pt: about 15). The full view prints the store's
  message when there is one, cut with "…" if it is longer; the compact view prints it only if it
  fits whole, else "0.10.2 is available". It covers no control and is hidden while an overlay is
  up.

## Naming

The limiter's speed knob is labelled **Response** (Fast … Slow). Its parameter ID is still
`character`, so saved sessions and presets load unchanged.

## Try it

```
cmake -B build -G Ninja -DLUFSMAXX_ACTIVATION=OFF
cmake --build build --target LufsMaxx_Standalone
build/plugin/LufsMaxx_artefacts/Standalone/LufsMaxx --demo --demo-preset=5
```

`--demo` feeds test audio so the meters move. `--demo-preset=N` starts on factory preset N.
`--demo-view=compact` opens in the compact view.

A default build asks the real store about 3 s after its window opens. Set
`LUFSMAXX_NO_UPDATE_CHECK=1` when you run it for anything else (the notice then never shows). To
see the notice, build with `-DLUFSMAXX_UPDATE_URL=http://127.0.0.1:8765` and serve
`/api/version` from a local test server.
