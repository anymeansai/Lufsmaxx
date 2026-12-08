# Ember: the AnyMeans plug-in look

Ember is the look shared by the AnyMeans plug-ins. LufsMaxx is the first plug-in built with it.

## The look in five rules

1. The chassis is near-black anodised metal. It carries no colour.
2. Colour appears only as light: LED rings, lamps, screens. The ramp runs magenta → coral → orange
   → amber → pale yellow (`ember::heat`).
3. Knobs are dark with a machined collar and a ring of LED segments that shows the value.
4. Screens are glass: a pixel grid, a sheen, a vignette, and text that glows.
5. Labels are Space Grotesk in capitals. Every number is DM Mono.

## Where the code is

| File | What it holds |
| --- | --- |
| `plugin/src/ui/Ember.h/.cpp` | The theme itself: palette, fonts, chassis, keys, knobs, LED rings, faders, glass. Nothing in it knows about LufsMaxx. |
| `plugin/src/ui/Style.h/.cpp` | The colours and fonts dialogs use (licence screens, About), mapped onto Ember. Also tells Ember where the font files are. |
| `plugin/src/ui/Controls.h/.cpp` | Controls attached to parameters: knobs, the fader, keys, selectors, the preset display, menus, tooltips. |
| `plugin/src/ui/Meters.h/.cpp` | The two screens: `MainScreen` (loudness, history, multiband) and `MeterStrip` (GR, in, out). |
| `plugin/src/PluginEditor.cpp` | The layout: 1120 × 720 base units, scaled as a whole from 75 % to 200 %. |

To use Ember in another plug-in: copy `Ember.h`, `Ember.cpp` and the six font files, then define
`ember::fontSources()` (see `Style.cpp`).

## What is built, what is not

Built: the full view, tooltips, the preset menu, the save / rename / delete dialogs, About, the
licence screens.

Not built yet: the compact view and the expanded multiband view that `UI-LAYOUT.md` describes.
`UI-SPEC.md` and `UI-LAYOUT.md` describe the earlier layout; where they differ from the code in
the full view, the code is the current design.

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
