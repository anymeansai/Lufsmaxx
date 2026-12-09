# LufsMaxx interface, version 2: visual direction and layout

> **Superseded in part (layout v4).** Positions and sizes now live in `docs/UI-LAYOUT.md` (v4),
> and the look (colours, materials, knob art) comes from an external skin. Sections 3 to 7 below
> are kept for reference only. Sections 8 to 13 (behaviour) still apply, using the v4 positions,
> with these v4 changes:
>
> - **Section 8 (History).** Peak Labels and Recovery sit in the History title row. Recovery is
>   read-only: five segments lit from the fast end up to `MeterFrame::speed`. It is not draggable;
>   its hover area is the indicator rect (tooltip only). The dB grid is drawn above the level fills,
>   as a low-contrast overlay, so every line crosses the whole plot. The 0 dB line sits 8 below the
>   well top. A peak label whose pill would cross the reduction trace is skipped.
> - **Section 9 (Spectrum).** MULTIBAND is always on screen under History; its expand key gives
>   it the whole graph area. The band strip becomes band cells: the band name over its live
>   reduction value, so the value is no longer under the lid. Each lid hangs from 0 dB on the
>   plot's own dB scale (12 dB reaches the −12 line), drawn as a translucent overlay above the
>   traces. Between the input and output traces, one "taken away" fill for every band (the same as
>   the legend swatch), not a colour per band. The plot shares the History plot's x (64 to 520)
>   and its left dB-label gutter. Frequency labels: 20, the three crossovers (121 Hz, 1.4 kHz,
>   6.8 kHz) and 20k; expanded adds 50, 200 and 500. A decade label within 10 units of another
>   label is left out (100, 1k, 2k, 5k, 10k); their grid lines stay. The default (short) view has
>   no frequency grid.
> - **Section 10 (Presets).** The category caption's slot is as wide as TRANSPARENT; the name
>   starts 8 after it and truncates with an ellipsis before the modified dot (full view at most
>   120 wide, compact 123.6). The compact view has no category caption: the category is the first
>   line of the window's tooltip.
> - **Section 11 (Meters).** Left to right: GR, then IN and OUT, then the Output fader. GR keeps its
>   own 0 to −12 dB scale and stands apart. IN (`MeterFrame::inputPeak`, after Gain) and OUT share
>   one 0 to −20 dBFS ruler with the fader, drawn once between them, so 0 dBFS is the same row on
>   both. Above IN, an over readout shows the held post-Gain peak above 0 dBFS ("0.0" when nothing
>   went over). OUT has an over lamp that holds until clicked. A click on a meter clears its holds
>   (and IN's readout, OUT's lamp). The loudness numbers sit in the display panel's head; v4 has no
>   ribbon and no loudness bar. **Reset feedback** (below) still applies, but the glow is on the
>   four loudness readout rects (`loud.integrated`, `loud.short_term`, `loud.momentary`,
>   `loud.true_peak_max` in the rects JSON, both views), not on a ribbon edge.
> - **Section 12 (Output).** Output is a vertical fader beside the OUT meter, not a knob. While
>   Gain Match is on, the fader cap is drawn in a "following Gain" state (this replaces the lighter
>   arc).
> - **Section 15 (Sizes).** Base sizes are 1120 x 720 (full) and 780 x 256 (compact). Scale: full
>   75 % to 200 %, compact 100 % to 200 %. Switching to compact keeps the scale but clamps it to at
>   least 100 %; switching back to full restores the full view's last scale (so the two views keep
>   separate scales where the clamp applies). The corner resizer has a rect in both views
>   (UI-LAYOUT sections 2 and 4). `screenFocus` is replaced by `mbExpanded` (MULTIBAND expanded or
>   not, default off).

Status: design spec, ready to build. Mockups (SVG source and 2x PNG renders) are in this folder:

| File | Shows |
|---|---|
| `ui-mockup-full.svg` / `.png` | The full window, 900 x 560, a session in progress |
| `ui-mockup-compact.svg` / `.png` | The compact window, 560 x 188, same session |
| `ui-mockup-states.svg` / `.png` | Tooltips (an option and a knob), the open preset menu, the licence screen and its error line |

All sizes in this document are **editor units**: pixels at 100 % window scale. The whole editor is
drawn at its base size and scaled as one (as now), so no component needs to know the zoom.

The engine is finished; nothing here touches `dsp/`. The data sources are the ones the backend
already provides (`MeterBridge`, `PresetManager`, `descriptions::`). Section 17 maps the owner's
nine requests to the parts of this spec that deliver them.

---

## 1. What changes, and why

The v1 editor was arranged like a well-known commercial maximizer: a big Gain knob with a
reduction ring down the left, a scrolling history in the middle, a column of meters and loudness
on the right, and a strip of separate module cards along the bottom. Version 2 changes every one
of those four things:

| v1 | v2 |
|---|---|
| Gain column on the left, Output as a small box under it | Gain and Output are equal knobs at the two ends of one **signal-flow deck**, each with its own meter |
| History in the middle with band bars beside it | One **display bridge** across the full width: History and Spectrum side by side, the bands' reduction drawn on the spectrum itself |
| Meters and loudness in a right-hand column | A horizontal **loudness ribbon** across the full width; IN / GR / OUT meters sit next to the knobs they belong to |
| Separate module cards | One machined **deck plate**, read left to right in processing order, sections divided by engraved lines with flow chevrons |
| Flat dark panels, grey arcs, orange accent | Deep spruce-graphite hardware with raised plates, recessed displays, physical knobs with lit jade arcs, amber for gain reduction |

---

## 2. Design principles

1. **Read it like the signal.** The deck runs in processing order, left to right:
   GAIN > LIFT > SOFT CLIP > LIMITER > PUNCH > OUTPUT. Input meter at the left end, output and
   reduction meters at the right end. A new user can follow the chain without a manual.
2. **Two colours carry meaning, everything else stays quiet.** Jade means "you set this, and it is
   on" (value arcs, lit switches, chosen options). Amber means "gain is being taken away" (history
   reduction, GR meter, peak labels). Ivory is audio level. Band colours appear only where bands
   are shown. Nothing decorative uses these colours.
3. **Hardware depth, honestly drawn.** Plates are raised and cast soft shadows; displays and value
   windows are recessed with an inner shadow and a lit lower lip; knobs stand on the plate with a
   knurled skirt, a machined cap and a soft drop shadow. Light always comes from the top. All edges
   are vectors so they stay sharp at 75 % and at 200 %.
4. **Every number is readable and steady.** All values use a monospaced face, so readouts do not
   jitter; every displayed level has a unit or a labelled scale; text contrast is at least 4.5:1.
5. **Say what it does, where you point.** Every control, every individual option and every meter
   has its own tooltip with a real explanation (the `descriptions::` table). Nothing needs the
   manual to be used well.

---

## 3. Palette (dark theme)

Hue family: a dark spruce graphite (green-grey, hue about 160°), lit by jade and amber. Not blue,
not brown, not neutral grey: it is LufsMaxx's own.

### Surfaces

| Token | Hex | Use |
|---|---|---|
| `chassisTop` / `chassisBottom` | `#141a18` / `#0b0f0e` | Window background, vertical gradient |
| `plateTop` / `plateBottom` | `#1f2725` / `#181f1d` | Raised plates (display bridge, deck), vertical gradient, dithered |
| `plateEdge` | white 16 % at top > 4 % at 12 % > black 45 % at bottom | 1-unit inner stroke of plates (bevel) |
| `well` / `wellTop` | `#090d0c` / `#060908` | Recessed displays, value windows, selector slots, meter tubes |
| `wellShadow` | black 85 %, blur 3, offset y +3 | Inner shadow of every well, clipped to it |
| `lip` | white 0 % > 10 % (top to bottom) | 1-unit ring just outside a well: the plate edge catching light |
| `grid` / `gridStrong` | `#1a2320` / `#2a3733` | Scale lines in displays; `gridStrong` for 0 dB and the -12 dB kink |
| `keyTop` / `keyBottom` | `#303b38` / `#232b29` | Raised keys (buttons), off |
| `keyOnTop` / `keyOnBottom` | `#3a4844` / `#2a3431` | Raised keys, on, and the chosen segment of a selector |
| `keyEdge` | white 22 % > 3 % > black 50 % | 1-unit inner stroke of keys |
| `skirtTop` / `skirtBottom` | `#3a4542` / `#161c1a` | Knob skirt (side), vertical gradient |
| `capHi` / `capMid` / `capLo` | `#46524e` / `#2d3734` / `#1b2220` | Knob cap, radial gradient centred at (36 %, 30 %) of the cap |
| `track` | `#1c2623` | Unlit part of a knob's value arc |
| `tooltipBg` / `tooltipEdge` | `#26302d` / `#3d4a46` | Tooltips, menus, dialogs |

### Ink (text)

| Token | Hex | Contrast on plate / well / key / tooltip | Use |
|---|---|---|---|
| `ink` | `#edf2ef` | 13.5 / 17.3 / 10.3 / 12.0 | Values, titles, labels of lit keys |
| `inkSoft` | `#b3c2bc` | 8.3 / 10.6 / 6.3 / 7.4 | Key labels (off), tooltip text, secondary values |
| `inkDim` | `#93a29c` | 5.7 / 7.3 / 4.4 / 5.1 | Captions, scale numbers, units, values of a module that is off. **Never on keys** (4.4:1) |
| `inkFaint` | `#5d6b66` | 2.7 / 3.5 | Not for text that must be read: knob ticks, flow chevrons, input-spectrum dashes, placeholder text |

### Signal

| Token | Hex | Use |
|---|---|---|
| `jade` | `#4fd8b1` | Value arcs, lit LEDs and power icons, chosen-option bar, Auto Reset on, Integrated marker, modified marker. Glow: same colour, 45 % opacity, blur 2 |
| `jadeDeep` | `#1f6b56` | Filled part of small indicator tracks (Recovery) |
| `jadePrimary` | `#6be3c0` > `#4fd8b1` | The one primary button (Activate); its text `#07140f` (10.6:1) |
| `amber` | `#ffb23f` | Gain reduction everywhere; text on amber `#1d1405` (10.1:1). Also Bypass icon while bypassed |
| `signal` | `#c9dbd4` | Output level line, spectrum line, meter tops, logo bars |
| `signalDim` | `#4e605a` | Input level behind the output (history) |
| `meterGradient` | `#355049` > `#8fb3a8` (75 %) > `#c9dbd4` | Level meter fill, bottom to top |
| `alert` | `#ff6b5e` | Errors only: licence errors, a meter over 0 dBFS (clip mark) |

### Bands (spectrum view, compact tooltips)

Ordered warm to cool, low to high; none is jade or amber. All are at least 5.7:1 on the well.

| Band | Range (from `crossoverFrequenciesHz()`) | Hex |
|---|---|---|
| Low | below ~121 Hz | `#ff7a6b` coral |
| Low Mid | ~121 Hz to ~1.4 kHz | `#f07ad0` orchid |
| High Mid | ~1.4 kHz to ~6.8 kHz | `#a98dfa` violet |
| High | above ~6.8 kHz | `#5cb8ff` sky |

---

## 4. Typography

Two families, both SIL OFL, both already shipped by Crème (copy the TTFs and OFL texts from
`creme-plug-in/assets/fonts` into `plugin/assets/fonts`; Inter can then be dropped):

- **Space Grotesk** (Regular, Medium, SemiBold): words.
- **DM Mono** (Regular, Medium): every number, so values never jitter.

This is the family tie with Crème (its dark look uses the same pair); the palette and forms are
LufsMaxx's own. Captions are UPPERCASE with letter spacing; names in running text are in Title or
sentence case, as in Crème.

| Role | Face | Size | Tracking | Colour |
|---|---|---|---|---|
| Wordmark "LufsMaxx" | SG SemiBold | 17.5 | +0.01 em | `ink` |
| "ANYMEANS" beside it | SG Medium | 8 | +0.22 em | `inkDim` |
| Section title (deck, display headers) | SG Medium, caps | 9.5 | +0.14 em | `ink` (`inkSoft` if the module is off) |
| Control caption ("CHARACTER", "STYLE") | SG Medium, caps | 8.5 | +0.14 em | `inkDim` |
| Small caption (meter names, band names, arc ends) | SG Medium, caps | 7 to 7.5 | +0.10 em | `inkDim` or band colour |
| Key label | SG Medium, caps | 8.5 (deck, ribbon) / 9 (header) | +0.10 em | `inkSoft`, `ink` when on |
| Selector option | SG Medium, caps | 8 to 8.5 | +0.08 em | `inkDim`, chosen `ink` |
| Preset name | SG Regular | 12.5 | 0 | `ink` |
| Preset category in the bar | SG Medium, caps | 8.5 | +0.14 em | `inkDim` |
| Knob value | DM Mono Regular | 10.5 (9.5 small knobs) | 0 | `ink`; `inkDim` when the module is off |
| Integrated loudness | DM Mono Medium | 22 | 0 | `ink` |
| Other loudness values | DM Mono Regular | 15 | 0 | `ink` |
| Scale numbers | DM Mono Regular | 8.5 (history), 8 (spectrum), 7.5 (loudness bar) | 0 | `inkDim` |
| Peak labels, band reduction values | DM Mono Medium | 9 / 9.5 | 0 | see 8 and 9 |
| Tooltip title / text / gesture line | SG SemiBold 11.5 / SG Regular 10.5 (line 14.5) / SG Regular 9 | | 0 | `ink` / `inkSoft` / `inkDim` |
| Menu item / menu header | SG Regular 11 / SG Medium caps 7.5 | | 0 / +0.18 em | `inkSoft` (`ink` under the mouse) / `inkDim` |

Compact view: titles 8, captions 6.5, values 9. Minimum text anywhere: 7 units in the full view,
6.5 in the compact view (which therefore has no 75 % size, see 15).

Fonts are made once (constructor or a shared font cache), never inside `paint()`.

---

## 5. Materials: how depth is drawn

Light comes from the top. Every surface is one of five materials; nothing else is invented.

### Chassis
Window background: `chassisTop` > `chassisBottom` vertical gradient, with an optional fine grain
(tiled 128 x 128 noise image at 3.5 % white; skip if it costs anything). Dither the gradient
(Crème's `Skin::renderPanelStrip` approach) so it never bands.

### Plate (raised)
Rounded rectangle, radius 10 (8 in compact). Fill `plateTop` > `plateBottom`. Two shadows below:
a wide one (black 55 %, blur 6, offset y +5) and a tight one (black 60 %, blur 1.5, offset y +1.5).
Inner 1-unit stroke `plateEdge` (bevel: light top edge, dark bottom edge). Engraved lines on a
plate are two 1-unit lines: black 55 % and, one unit lower (or right), white 6 %.

### Well (recessed)
Rounded rectangle (radius 6 for displays, 3.5 for value windows, 5 for selector slots, 2 for meter
tubes). Fill `wellTop` > `well`. Inner shadow: a stroke of the shape, black 85 %, 8 units wide,
blurred 3, offset y +3, clipped to the well (shallower for small wells: 5 wide, blur 2). A 1-unit
`lip` ring just outside. Displays add a faint glass sheen: white 3.5 % at the top fading to 0 at
35 % of the height.

### Key (raised push button)
Radius 5 (4 in compact, 3 for tiny). `keyTop` > `keyBottom`, or `keyOn*` when on. Shadow black
60 %, blur 2, offset y +2.5. Inner stroke `keyEdge`. Pressed: shadow offset 0.5, fill one step
darker, contents move down 0.5. An **LED** sits 10 units from the left edge: radius 2.6 (2.2 on
keys under 18 high); on = `jade` dot with a 45 % jade glow (radius x 2.4, blur 2) and a small white
specular dot; off = `#0b100e` dot with a dark rim and a faint lower highlight.

### Knob
From the plate up (see the mockup's Gain knob):

1. **Collar**: a recessed ring (well material) of radius `r + max(6, 0.13 d)`, where `d` is the
   knob body diameter and `r = d / 2`.
2. **Scale ticks** (Gain and Output only): 11 ticks outside the collar every 27°, 1.2 wide,
   `inkFaint`; 0 %, 50 %, 100 % are longer.
3. **Value arc** inside the collar at radius `r + max(3.2, 0.065 d)`, 270° sweep from 7:30 to
   4:30. Track `track`, width 2.6 (2.2 under 56). Value in `jade` with its glow. Module off: the
   arc turns `inkFaint`, no glow. (Bipolar parameters, if any appear later, start at 12 o'clock.)
4. **Drop shadow**: a disc of radius `r`, black 70 %, offset y `0.07 d + 1.5`, blur 3 (2 for
   small knobs).
5. **Skirt**: disc of radius `r`, `skirtTop` > `skirtBottom`, with knurling: 48 radial grooves
   (36 under 56) from `0.86 r` to `0.985 r`, black 38 %, 1.1 wide; rim stroke with the bevel
   gradient.
6. **Cap**: disc of radius `0.80 r`, radial gradient `capHi` > `capMid` (55 %) > `capLo`, centred
   upper left; its own small shadow (black 45 %, blur 1, y +0.8) and bevel rim.
7. **Pointer**: a line from `0.30` to `0.86` of the cap radius at the value angle, `ink`, width
   2.6 (2.0 small), round caps. `inkSoft` when the module is off.

Knob sizes (body diameter `d`): Gain and Output 56, Character 50, Lift / Mix / Punch 44, Stereo 30,
compact 28.

**Rendering in JUCE.** Items 1, 2, 4, 5 and 6 never change: render them once per size and scale
into an `Image` (or into the editor's cached background layer) and redraw only the arc and the
pointer when the value changes. Plate and well shadows are likewise drawn once into the cached
background; nothing blurs per frame. Re-cache on scale change only.

### Value window
A small well (3.5 radius, 17 high) under each knob with the value centred in DM Mono. Double-click
it to type a value (as now). This replaces v1's plain value text.

### Selector (choice parameters)
A recessed slot; the chosen option is a **raised key sitting in the slot** (`keyOn`), with a short
lit jade bar: on its left edge for vertical selectors, under the text for horizontal ones 20 high
or more; on smaller horizontal selectors the chosen label itself turns `jade` instead. Options not
chosen are plain `inkDim` text on the slot. Hover: white 5 % on the option.

### Module power switch
A round key (radius 7.5; 5.5 compact) left of the section title, with a power symbol: `jade` with
glow when on, `inkDim` when off. When a module is off, its title turns `inkSoft`, arcs turn
`inkFaint` and values `inkDim`; its controls stay fully usable (setting Mix before switching on
is normal).

---

## 6. Full layout (base 900 x 560)

![Full](ui-mockup-full.png)

### Regions

| Region | Rect (x, y, w, h) | Material |
|---|---|---|
| Header | 0, 0, 900, 48 | chassis |
| Display bridge | 16, 56, 868, 214 | plate |
| History screen | 26, 82, 548, 178 | well |
| Spectrum screen | 592, 82, 282, 178 | well |
| Loudness ribbon | 16, 279, 868, 46 | well, on the chassis |
| Deck | 16, 334, 868, 210 | plate |

### Header (y 0 to 48; keys 28 high at y 10)

| Item | Rect | Notes |
|---|---|---|
| Logo mark | 16, 12, 24, 24 | Raised tile, four `signal` bars under an `amber` ceiling line (the v1 mark, recoloured) |
| Wordmark | x 49, baseline 30 | "LufsMaxx", then "ANYMEANS" at x 144 |
| Previous preset | 312, 10, 26, 28 | key, chevron icon |
| Preset window | 342, 10, 222, 28 | well; see 10 |
| Next preset | 568, 10, 26, 28 | key |
| Save | 602, 10, 28, 28 | key, tray-and-arrow icon |
| Delta | 660, 10, 62, 28 | key, triangle icon + "DELTA"; lit (`keyOn`, jade icon) while on |
| Compact view | 730, 10, 28, 28 | key, inward-arrows icon |
| About and settings | 764, 10, 28, 28 | key, gear icon (an "i" in the first draft) |
| Bypass | 800, 10, 84, 28 | key, power icon + "BYPASS"; while bypassed the icon and an LED-style underline turn `amber`, and the deck dims to 60 % so it is obvious nothing is processed |

The v1 hint line ("Drag to adjust...") goes away: the gesture line lives in the knob tooltips.
Delta sits with Bypass because both are listening modes, not processing.

### Display bridge (16, 56, 868, 214)

- Header row inside the plate, baseline y 74: "HISTORY" at x 30, its legend (swatches + OUTPUT,
  INPUT, REDUCTION), the **Peak values** toggle (LED + label), the **Recovery** indicator (see 8)
  and an expand icon at x 566. "SPECTRUM" at x 596 with "BAND REDUCTION", expand icon at x 866.
- Engraved vertical divider at x 583 between the two screens.
- **Expand.** Clicking a screen's expand icon (or double-clicking its header row) gives that view
  the whole width of the bridge (26 to 874) and hides the other; the icon turns into "collapse"
  and the hidden view's name stays in the header as a tab to switch back. Remembered per instance
  (see 15). Default: both shown.

### Loudness ribbon (16, 279, 868, 46): see 11

### Deck (16, 334, 868, 210)

Title row baseline y 356. Knob centres y 422 (Stereo knobs y 418). Value windows y 462 to 479.
Key rows y 488 and y 513, 20 high. Engraved dividers between sections from y 366 to 532, each with
a flow chevron (`inkFaint`, 3.6) at the title row.

| Section | x range | Contents |
|---|---|---|
| GAIN | 28 to 170 | IN meter (two 5-wide tubes at x 34, y 376 to 472, "IN" under it); **Gain** knob (56, ticks) at x 110; value "+6.40 dB"; keys **Gain Match** (58, 488, 104, 20) and **DC Filter** (58, 513, 104, 20) |
| LIFT | 184 to 262 | power switch + title; **Lift Amount** knob (44) at x 223; value; "LIFTING" activity bar (50 x 5 well, `jade` fill = `MeterFrame::liftDb` on a 0 to 10 dB scale) and its value "+0.6 dB" |
| SOFT CLIP | 276 to 404 | power + title; "MIX" knob (44) at x 306 with value; "SHAPE" vertical selector Low / Mid / High (346, 380, 52, 78) |
| LIMITER | 418 to 654 | "CHARACTER" knob (50) at x 450 with arc-end captions "LOUD" and "SMOOTH" and value "2.00"; "STYLE" vertical selector Open / Balanced / Tight / Hard (494, 380, 66, 100); engraved divider at x 571; "STEREO": **Trans** and **Sustain** knobs (30) at x 594 and 634 with values, **Link** key (583, 488, 62, 20) |
| PUNCH | 668 to 740 | power + title; **Punch Amount** knob (44) at x 704; value |
| OUTPUT | 754 to 872 | **Output** knob (56, ticks) at x 793; value "-0.10 dB"; **True Peak** key (754, 488, 90, 20); meters: GR tube at x 845 (amber, from the top), OUT tubes at x 856 and 863, y 376 to 472, labels "GR" (amber) and "OUT" under them |

Section titles use the parameter names, so the deck reads as the chain. In the LIMITER section the
Stereo pair keeps its v1 behaviour (Link moves both).

---

## 7. Compact layout (base 560 x 188)

![Compact](ui-mockup-compact.png)

Same materials and order, smaller: one row of small knobs, one row of switches and selectors, one
loudness line. No history or spectrum. Every parameter is still visible and adjustable.

| Region | Rect | Contents |
|---|---|---|
| Header | 0, 0, 560, 30; keys 20 high at y 6 | logo (10, 6, 19), wordmark 13 at x 36; prev (112), preset window (135, 172 wide), next (310), save (334); Delta (438, 24 wide, icon only), Bypass (466, 62), **Full view** (532, 20, expand icon) |
| Plate | 8, 34, 544, 146, radius 8 | titles baseline y 48; knob centres y 75; values baseline y 106; captions y 115; switch row y 121 to 137 |
| Loudness line | 16, 145, 528, 26 (well) | "INT -9.1 LUFS", "SHORT -8.6", "MOM -8.2", "TP MAX -0.1 dBTP", Auto Reset key (386, 84 wide), Reset key (476, 60 wide) |

Sections (x ranges): GAIN 16 to 90, LIFT 98 to 138, SOFT CLIP 146 to 222, LIMITER 230 to 388,
PUNCH 396 to 448, OUTPUT 456 to 544 (meters GR / OUT L / OUT R at x 516 to 536).

### Every parameter is reachable

| Parameter | Full view | Compact view |
|---|---|---|
| Gain | knob 56 | knob 28 |
| Output | knob 56 | knob 28 |
| Gain Match | key with LED | key "MATCH" with LED (tooltip title "Gain Match") |
| True Peak | key with LED | key "TRUE PEAK" with LED |
| DC Filter | key with LED | key "DC" with LED |
| Character | knob 50 | knob 28, caption CHARACTER |
| Style | vertical selector, 4 options | horizontal selector OPEN / BAL / TIGHT / HARD (tooltips give the full name) |
| Lift on/off, Lift Amount | power switch, knob 44 | power switch, knob 28, lifting bar |
| Soft Clip on/off, Mix, Shape | power switch, knob 44, vertical selector | power switch, knob 28, horizontal selector LOW / MID / HIGH |
| Punch on/off, Punch Amount | power switch, knob 44 | power switch, knob 28 |
| Stereo Transient, Stereo Sustain, Link | knobs 30, Link key | knobs 28 (TRANS, SUSTAIN), link-icon key |
| Delta, Bypass | header keys | header keys |
| Presets | full preset bar | prev / window with menu / next / save |
| Loudness reset, auto reset | ribbon keys | loudness-line keys |

Switching views: the header key (Compact / Full view). The window keeps its scale factor across
the switch and changes only its base size; the host is asked to resize (`setSize`), and if it
refuses, the content is scaled to fit. Remembered per instance (see 15).

---

## 8. History view

- **Time**: the last 8 s, newest at the right, scrolling smoothly (one point per pixel-unit; the
  bridge supplies `historyPointsPerSecond()`).
- **Scale: two slopes, eight equal divisions.** 0 to -12 dB takes the top half in 3 dB steps;
  -12 to -36 dB takes the bottom half in 6 dB steps. So the grid lines at **-3, -6, -9, -12, -18,
  -24, -30** are evenly spaced, and the top half, where reduction and loud output live, gets twice
  the detail. Lines are 1 unit, `grid`; 0 dB and -12 dB (the kink) use `gridStrong`. Labels at
  each line in a 26-unit gutter on the left, right-aligned, DM Mono 8.5 `inkDim`, with a real
  minus sign ("−6").
- **Drawing order**: input (after Gain) as a filled area from the bottom in `signalDim` (55 % to
  15 %); output as a filled area from the bottom (`#9fb8b0` 75 % > `#5f7c74` 55 % > `#2c3d38` 35 %)
  with a 0.9-unit `signal` line at 55 %; then reduction **from the top** on the same dB scale:
  `amber` fill at 20 % and a 1.4-unit `amber` line with a soft amber glow. A reduction of 6 dB
  therefore touches the -6 line. A 14-unit fade at the left edge (well colour, 70 % to 0).
- **Ceiling**: when Output is below -0.5 dB, a dashed 1-unit `inkDim` line at the Output level.
- **Peak values** (the min/max reduction labels), on by default, toggled in the header:
  - The history is cut into fixed **2.5 s segments**, aligned to absolute history positions so a
    label never moves or flickers once placed. When a segment has fully arrived (plus 0.25 s, so a
    peak at its edge can be judged), run `MeterBridge::findReductionPeaks` on it once and keep the
    result: absolute index, value, kind.
  - **Deepest** peak (most reduction) of the segment: always labelled if it is at least 0.5 dB.
    Filled `amber` pill, 30 x 13, radius 3, text `#1d1405` DM Mono Medium 9, e.g. "−7.8".
  - **Lightest** peak (least reduction) of the segment: labelled only if the segment has at least
    2 peaks, it is at least 1.0 dB less than the deepest, and it is at least 48 units from every
    other label. Outlined pill: well colour 90 %, 1-unit `amber` border, `amber` text.
  - Each label hangs 9 units below its peak on a 1-unit amber leader, with a 2-unit amber dot on
    the peak. A label that would overlap another (4 units padding) is skipped.
  - Fade in over 150 ms when placed; fade out across the left 40 units.
  - Result: at most two labels per 2.5 s, typically 3 to 5 on screen. Values are rounded to
    0.1 dB.
- **Recovery** indicator (v1's Speed), in the history header: "RECOVERY fast [track] slow", a
  58 x 4 well with a `jadeDeep` fill and a 3.2-radius `jade` dot at `MeterFrame::speed`
  (eased over 150 ms). Hidden (dot gone) when there is no audio.
- **No audio** (bridge reports nothing new): the history stops scrolling and keeps its last
  picture; peak labels stay. Bypass: keeps scrolling, reduction reads 0.

---

## 9. Spectrum view with band reduction

The answer to "show a spectrum and the reduction in each band": the reduction is drawn on the
spectrum, in the band's colour, and also as a lid with a number, so it can be read both ways.

- **Source**: `MeterBridge::readLatest(Tap::input / Tap::output, ...)`, both mono, on the message
  thread at 30 Hz. FFT 8192 points at 44.1/48 kHz (16384 at 88.2 kHz and up), Hann window, 50 %
  overlap reuse of the latest samples. Skip the update when `tapSamplesWritten` has not changed.
  Align the two taps by the plug-in latency (the output lags).
- **Axes**: log frequency 20 Hz to 20 kHz across the screen (6 units padding); labels 50, 100,
  200, 500, 1k, 2k, 5k, 10k at the bottom (DM Mono 8, `inkDim`) with 1-unit `grid` lines.
  Level: 0 to -48 dB over the plot height after a **+4.5 dB/octave tilt** around 1 kHz (so a
  typical mix reads level), dotted `grid` lines at -12, -24, -36.
- **Smoothing**: 1/6-octave smoothing; ballistics: rise instantly, fall 12 dB/s. Same for both
  traces so their difference stays honest.
- **Output spectrum**: compensate the Output setting (`output level − Output dB`) so input and
  output compare like for like. Filled area `signal` 32 % > 3 %, line `signal` 1.3.
- **Input spectrum** (x Gain): a dashed 0.8 line in `inkDim`.
- **What each band took away**: the area between the input and the output trace is filled in that
  band's colour at 55 %. At the crossovers the fill follows the curves (the bands overlap a little,
  so it blends instead of stepping).
- **Band strip**: along the top, 15 high, one chip per band spanning its frequency range: band
  colour at 16 %, the band's name in its colour (SG Medium 7.5 caps): LOW, LOW MID, HIGH MID, HIGH.
- **Reduction lids**: under each chip a lid hangs down by the band's current reduction,
  `MeterFrame::bandReductionDb[b]`, on a 0 to 12 dB scale over 56 units: band colour 20 % fill
  and a 2-unit edge line in the band colour with a soft glow. Under the edge, the value
  ("−4.2", DM Mono Medium 9.5, band colour) on a small well-coloured backing (72 %) so it stays
  readable over the trace. Lids use the v1 BandMeters ballistics (fast down, 300 ms release).
- **Crossover lines**: dashed 1-unit `inkFaint` verticals at the three
  `crossoverFrequenciesHz()`, from the strip to the bottom.
- **Band tint**: each band's whole column carries its colour at 4.5 %, so the bands read even in
  silence.
- **Expanded** (full bridge width): the same drawing, wider; the frequency labels add 20, 30, 300,
  3k and 20k.
- **No audio**: traces fade to 30 % over 1 s and freeze; lids fall to 0.

---

## 10. Preset bar

Header, centred (rects in 6). Compact: the same pieces, smaller.

- **Window** (well, glass sheen): category caption (factory presets: START, TRANSPARENT, LOUD,
  CHARACTER, DELIVERY; user presets: USER) then the name in SG Regular 12.5 `ink`, then the
  **modified marker**, then an engraved divider and a down chevron. Click anywhere on the window to
  open the menu. With no current preset: "No preset" in `inkDim`.
- **Modified marker**: a 3-radius `jade` dot with a soft glow, right after the name, shown while
  `isModified()` (poll from the editor timer). Tooltip: `descriptions::key::presetModified`.
- **Previous / Next**: `loadPrevious()` / `loadNext()` (they wrap, factory then user).
- **Save** (tray icon): `save()` when `canSave()`, else opens Save As (factory presets cannot be
  overwritten). A short confirmation replaces the category caption for 1.5 s: "SAVED" in `jade`.
- **Menu** (see the states mockup): a `tooltipBg` panel, radius 8, shadow black 60 % blur 8,
  under the window and the same width or 240 minimum. Category headers (SG Medium caps 7.5,
  `inkDim`), the factory presets under them, then USER with the user presets (call
  `refreshUserPresets()` as it opens), a separator, then **Save As..., Rename..., Delete, Show Preset
  Folder** (Rename and Delete greyed for factory presets). The current preset has a jade check and
  a jade 14 % row; a modified current preset shows "modified" in `jade` at the right. Row under the
  mouse: white 6 %. Each row's tooltip is the preset's `description`.
- **Save As / Rename**: an inline card over the dimmed editor (same as the licence card style):
  a name field (well), Cancel and Save keys; if the name exists, the card says so in one line and
  the Save key becomes "Replace". **Delete**: the same card asks "Delete 'Name'? The settings stay
  as they are." Errors from `PresetManager` (`juce::Result`) are shown verbatim in that card.
- Presets never change Bypass, Delta or Gain Match (backend rule); nothing in the UI suggests
  otherwise.

---

## 11. Meters and the loudness ribbon

### Level and reduction meters (deck)
Tubes are wells 5 wide, 96 high, radius 2. IN (left of Gain): two tubes, scale +6 to -48 dB
(top 0 dB tick at 10 % from the top, marked by a 2-unit `inkFaint` tick on the outside), fill
`meterGradient`, a 1.2-unit `ink` peak-hold line (hold 1.5 s, then fall 20 dB/s). Above 0 dBFS
the top 3 units of the tube turn `alert` until clicked. GR (right section): one tube, amber fill
from the top, 0 to 12 dB, total reduction (`totalReductionDb`). OUT: two tubes like IN. Click any
meter to clear its holds. Tooltips: `meterInput`, `meterReduction`, `meterOutput`.

### Loudness ribbon (16, 279, 868, 46)
A recessed strip on the chassis. Left to right:

| Item | Position | Detail |
|---|---|---|
| INTEGRATED | caption x 30, value x 29 baseline 317 | DM Mono Medium 22, "LUFS" after it. "--" when nothing measured yet |
| Divider | x 134 | engraved |
| SHORT-TERM / MOMENTARY / TRUE PEAK MAX | x 148 / 240 / 332 | DM Mono 15 with "LUFS" / "dBTP" units. True Peak Max turns `alert` above -1.0 dBTP if True Peak is on, above 0.0 if it is off |
| Divider | x 440 | |
| LOUDNESS bar | 456 to 692 | -36 to 0 LUFS, a 7-high well: momentary as a gradient fill, short-term as a 1.5 `ink` tick, integrated as a `jade` triangle under the bar; scale numbers under it |
| Divider | x 706 | |
| **Auto Reset** | key (720, 290, 92, 24) with LED | `getLoudnessAutoReset()` / `setLoudnessAutoReset()`; on by default; tooltip `loudnessAutoReset` explains it restarts the measurement each time playback starts |
| **Reset** | key (818, 290, 56, 24), reset-arrow icon | `requestLoudnessReset()` |

**Reset feedback**: whenever `loudnessResetCount()` changes (manual or automatic), the four values
show "--" and the ribbon's inner edge glows `jade` at 35 %, fading over 600 ms. A user sees each
automatic reset happen as playback starts.

---

## 12. Gain, Output and Gain Match

- **Output is a control of its own**: a full-size knob with scale ticks at the right end of the
  deck, mirroring Gain, with its own value window and the True Peak key under it. It is labelled
  by the OUTPUT section title.
- **Gain Match** (`params::id::link`, off by default): the key under the Gain knob. While on and
  the user drags Gain, Output moves the other way by the same amount (UI-only, as now). While
  Gain Match is on, the Output knob's value arc is drawn in a lighter jade (`#9be8d2`), so it is
  clear that Output follows Gain. Tooltip (`descriptions` entry for `link`) says it is for level-matched
  comparison with Bypass.

---

## 13. Tooltips

- **Content**: `descriptions::tooltip(key)`: a title line and the explanation. Every control,
  every **individual option** (`choiceKey(style, i)`, `choiceKey(clipShape, i)`), every meter,
  both views, the peak labels, the preset bar parts and the loudness keys. Never the same sentence
  twice.
- **Knobs** add a gesture line under a thin engraved rule: "Drag · Shift: fine · Double-click:
  reset" (SG Regular 9, `inkDim`). Value windows: "Double-click to type a value".
- **Look**: `tooltipBg` panel, 1-unit `tooltipEdge`, radius 7, shadow black 55 % blur 6 offset
  y +6; padding 12 x 12; a 6-unit caret pointing at the control. Width: the text's natural width up
  to **240 units**, then it wraps (shorter tips are narrower).
- **Placement**: below the control, centred on it, caret at the top. If it would leave the window,
  flip above; for controls in a vertical stack (selector options) place it to the right (left if
  no room), caret on the side. Never cover the control itself. Inside the window only (draw it as
  a child of the editor, not a desktop window, so it scales with the editor and works in every
  host).
- **Timing**: appears after **600 ms** of rest over a control; once one is showing, moving to
  another control shows the next after **120 ms** (for 1.5 s after the last tip closed). Hides on
  mouse down, on drag, on scroll and when the mouse leaves. No tooltip while dragging.
- Accessibility: the same title and text become the component's accessible title and help text.

---

## 14. Licence screen, About, dialogs

Same materials as the editor, so activation looks like part of the product.

- **Licence screen** (see the states mockup): the editor behind is drawn as usual but dimmed with
  black 65 %; centred card 380 x 300, a raised plate with radius 12 and the plate shadows. Logo
  tile 26 + wordmark 18; one line of explanation (`inkSoft`); "LICENCE KEY" caption; key field as a
  well 32 high (DM Mono 12, placeholder `XXXXX-XXXXX-XXXXX-XXXXX` in `inkFaint`); helper line in
  `inkDim`; keys "Buy a licence" (plain key) and **Activate** (the only `jadePrimary` button in
  the product, text `#07140f` SG SemiBold 9 caps); engraved rule; help line "One key activates one
  computer. Help: support@anymeansaudio.com". Status/error lines (from `LicenceManager`, verbatim)
  sit above the keys with an `alert` LED for errors, a `jade` LED for success; the keys stay.
- **About and settings** (the gear key in the header): the same card: wordmark, "Mastering
  limiter", version, "AnyMeans Audio"; engraved rule; SETTINGS caption with the **Check for
  updates** switch (default on; kept in the user settings file; the row is left out when the
  build has no update check or `LUFSMAXX_NO_UPDATE_CHECK=1` is set); LICENCE caption with LED +
  "Activated on this computer", masked key, Deactivate key; footer "Set in Space Grotesk and DM
  Mono, under the SIL Open Font License 1.1". Close key top right; Escape or a click outside
  closes it. Exact positions: `docs/EMBER.md`.
- **Preset dialogs** (Save As, Rename, Delete): the same card style, 320 wide.

---

## 15. Sizes, scaling and saved UI state

- Full view: base 900 x 560, resizable **75 % to 200 %** with a fixed aspect ratio (corner
  resizer drawn as three engraved diagonal lines). Compact: base 560 x 188, **100 % to 200 %**.
- One scale factor is shared by both views; switching view keeps it.
- Per-instance UI state, saved with the session (needs a small addition to the processor's state,
  alongside the existing editor size): `viewMode` (full / compact, default full), `uiScale`
  (default 1.0), `screenFocus` (both / history / spectrum, default both), `peakLabels` (default
  on). Older sessions load with the defaults. None of these are parameters.
- Repaint budget: one editor timer at 60 Hz (30 Hz is fine on slow machines). Readouts repaint
  only on change; the cached background layer is never repainted per frame.

---

## 16. Original, and how to keep it that way

- Do not reintroduce a big gain knob column, a right-hand meter column or separate module cards.
- The forms are ours: the knurled-skirt knob in a recessed collar, value windows under knobs, the
  flow-chevron deck, the two-slope history scale with peak tags, the lidded band spectrum and the
  horizontal loudness ribbon.
- The style note (another company's synth) informed only the quality: depth, soft shadows,
  physical knobs. Its colours (light blue body, black screens), panel shapes, notched tabs and
  layout are not used.
- Wording stays plain and our own (the `descriptions::` table is the source of every sentence).

---

## 17. The owner's nine requests, mapped

| # | Request | Delivered by |
|---|---|---|
| 1 | Collapsible view, every parameter reachable | 7 (compact layout and the reachability table) |
| 2 | History: min/max reduction labels on passing peaks; lines at -3, -6, -9, -12, -18, -24, -30 | 8 |
| 3 | Original look and layout | 1, 2, 3, 5, 6, 16 |
| 4 | Spectrum with reduction per band | 9 (plus the expand option in 6) |
| 5 | Real tooltip for every setting and every option | 13 |
| 6 | LUFS auto reset on playback start | 11 (Auto Reset key, reset feedback) |
| 7 | Output its own control; Link renamed Gain Match, off, explained | 6, 12 |
| 8 | Factory and user presets | 10 |
| 9 | New instance: Lift 0 dB, Soft Clip Mix 0 %, Punch 0 %, all off; Character 2.00 | backend defaults; the UI shows them as dimmed modules with empty arcs (see the Punch section in the mockup) |

## 18. Build notes

- Suggested files: `ui/Theme.h` (all tokens above), `ui/Materials.*` (plate, well, key, LED,
  engraved line, cached shadows), `ui/Knob.*`, `ui/Selector.*`, `ui/HistoryView.*`,
  `ui/SpectrumView.*`, `ui/LoudnessRibbon.*`, `ui/PresetBar.*`, `ui/Tooltip.*`, `ui/Deck.*`,
  `ui/CompactView.*`. Keep `Controls.*` attachments and gestures; restyle.
- Fonts: add Space Grotesk (Regular, Medium, SemiBold) and DM Mono (Regular, Medium) with their
  OFL files from Crème; update the About credit.
- The mockup SVGs name the fonts by their installed family names ("Space Grotesk Medium", "DM Mono
  Regular"); install the TTFs to view them exactly. Render: `rsvg-convert -z 2 file.svg -o file.png`.
