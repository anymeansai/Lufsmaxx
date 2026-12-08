# LufsMaxx layout (v3): positions and sizes only

This file fixes **where everything goes and how big it is**. It does not set the look.
Colours, materials, shadows, fonts, knob art and icons belong to the skin designer.

- Units are base units at 100 % scale (1 unit = 1 px at 100 %). Deliver art at **2x**.
- Rects are `(x, y, width, height)` from the top-left of the window.
- The wireframes are grey on purpose. Blue text in them is notes, not design.
- Redraw them: `python3 docs/layout/make_layout.py` (same numbers as this file).
- Behaviour (history drawing, spectrum maths, peak labels, presets menu, tooltips, meters) is in
  `docs/UI-SPEC.md` sections 8 to 13. Its sections 3 to 7 (palette, materials, old layout) are
  replaced by this file plus the new skin.

| View | Base size | Wireframe |
|---|---|---|
| Full | 1000 x 680 | `docs/layout/layout-full.png` |
| Full, Spectrum tab | same panel | `docs/layout/layout-spectrum.png` |
| Compact | 720 x 236 | `docs/layout/layout-compact.png` |

![Full view](layout/layout-full.png)

## 1. Brief for the skin designer

1. Keep every rect in this file. Moves or size changes of up to 8 units are fine.
2. The **Gain knob is the hero**: the largest and most detailed object. Output and Character
   are small knobs. Rack knobs are the same small size. Stereo knobs are smaller still.
3. Every control needs these states: normal, hover, pressed or dragging, on and off (switches),
   disabled (module switched off: its knobs and keys dim but stay usable).
4. Every option of a selector (Style: 4, Soft Clip Shape: 3) is its own button, so each one can
   show its own tooltip on hover. Do not merge them into one stepped knob.
5. Text: smallest size 7 units in the compact view, 8 in the full view. Numbers in a fixed-width
   (tabular) figure style so values do not jitter.
6. Original look only. Do not copy iZotope Ozone/Maximizer or any other product's art, colours
   or layout details.
7. Must read well at 75 % scale and stay sharp at 200 %.

## 2. Full view (1000 x 680)

### Regions

| Region | Rect | Holds |
|---|---|---|
| Header | 0, 0, 1000, 52 | logo, presets, Delta, view switch, About, Bypass |
| Display panel | 16, 64, 588, 428 | loudness numbers, History or Spectrum graph |
| Hero panel | 620, 64, 364, 428 | Gain (big), meters, Output, Character, True Peak, DC Filter |
| Signal-chain rack | 16, 504, 968, 160 | Lift > Soft Clip > Limiter > Punch, in signal order |

### Header (0, 0, 1000, 52)

| Item | Rect | Notes |
|---|---|---|
| Wordmark "LUFSMAXX" | x 24, baseline 33 | about 140 wide |
| Previous preset | 339, 12, 28, 28 | |
| Preset window | 371, 12, 224, 28 | category caption, name, modified dot, menu arrow; click opens the menu |
| Next preset | 599, 12, 28, 28 | |
| Save preset | 633, 12, 28, 28 | |
| "ANYMEANS" | x 704, baseline 31 | brand text |
| Delta | 776, 12, 64, 28 | key with lamp |
| Compact view | 848, 12, 28, 28 | switches to the compact view |
| About | 882, 12, 28, 28 | |
| Bypass | 928, 10, 48, 32 | round power key; while on, the rest of the UI dims |

### Display panel (16, 64, 588, 428)

| Item | Rect / position | Notes |
|---|---|---|
| "INTEGRATED" caption | x 36, baseline 94 | |
| Integrated value | x 34, baseline 142, text 46 high | "−9.2", then "LUFS" at x 140. "--" before anything is measured |
| View tabs | 424, 80, 164, 26 | two halves: HISTORY (426, 82, 80, 22), SPECTRUM (506, 82, 80, 22). Default History |
| Auto Reset | 424, 114, 96, 24 | key with lamp, on by default |
| Reset | 526, 114, 62, 24 | key, reset icon |
| Graph well | 36, 158, 552, 238 | recessed screen; contents depend on the tab |
| Short-term | caption x 36 y 424; value x 36 baseline 454, 21 high | unit "LUFS" at x 88 |
| Momentary | x 148 (same rows) | unit at x 200 |
| True Peak Max | x 260 (same rows) | unit "dBTP" at x 312 |
| Recovery | caption x 396 y 424; track 396, 442, 80, 6 | dot shows how fast the limiter recovers; "fast" / "slow" under the ends |
| Peak Labels | 490, 428, 98, 24 | key with lamp, on by default; shows or hides the history labels |

**History tab** (inside the graph well):

| Item | Rect / position | Notes |
|---|---|---|
| dB labels | right-aligned at x 60 | −3, −6, −9, −12, −18, −24, −30 |
| Plot | x 64 to 546, y 168 to 386 | 0 dB at y 168, −12 dB at y 277, −36 dB at y 386 |
| Grid lines | full plot width at each label | lines at −3, −6, −9, −12, −18, −24, −30 (y 195, 222, 250, 277, 304, 332, 359); 0 and −12 stronger |
| Band reduction bars | x 556, 563.5, 571, 578.5; each 6 wide; y 176 to 372 | Low, Low Mid, High Mid, High; fill from the top; caption "BANDS" at y 388 |
| Peak labels | pill about 30 x 13, hanging 9 below the peak | filled = deepest reduction in the stretch, outlined = lightest; behaviour in UI-SPEC 8 |

![Spectrum tab](layout/layout-spectrum.png)

**Spectrum tab** (same well, replaces the history):

| Item | Rect / position | Notes |
|---|---|---|
| Plot | x 42 to 582 | log frequency, 20 Hz to 20 kHz |
| Band strip | y 164 to 179 | one chip per band across its frequency range: LOW, LOW MID, HIGH MID, HIGH |
| Reduction lids | from y 180 down, 0 to 12 dB over 56 units | each band's lid drops by its reduction; value under the lid edge |
| Spectrum area | y 184 to 372 | output filled, input dashed, the gap between them filled per band (what that band took away) |
| Crossover lines | at about 121 Hz, 1.4 kHz, 6.8 kHz | dashed |
| Frequency labels | baseline y 385 | 50, 100, 200, 500, 1k, 2k, 5k, 10k |

### Hero panel (620, 64, 364, 428)

| Item | Rect / position | Notes |
|---|---|---|
| **Gain knob** | centre (752, 186); body 128 across; value ring radius 92 | the hero. Scale ticks at radius 99 to 106, numbers 0 / 5 / 10 / 15 / 20 at radius 116 |
| "GAIN" label | centred x 752, baseline 302 | |
| Gain value | centred x 752, baseline 319 | "+6.40 dB"; double-click to type |
| Gain Match | 706, 330, 92, 22 | key with lamp; while on, turning Gain moves Output the other way |
| Divider | y 370, x 636 to 968 | |
| IN meter | two bars: 886, 86, 6, 244 and 895, 86, 6, 244 | label "IN" at y 348 |
| GR meter | 908, 86, 24, 244 | 16 segments, fills from the top; label "GR" y 348; value "−3.4" y 364 |
| OUT meter | two bars: 945, 86, 6, 244 and 954, 86, 6, 244 | label "OUT" y 348 |
| Output knob | centre (670, 412); body 44; ring radius 28 | label y 456, value y 471 |
| Character knob | centre (770, 412); body 44; ring radius 28 | label y 456, value y 471 |
| True Peak | switch 846, 401, 44, 22 | label y 460, "ON"/"OFF" y 475 |
| DC Filter | switch 922, 401, 44, 22 | label y 460, "ON"/"OFF" y 475 |

### Signal-chain rack (16, 504, 968, 160)

Modules left to right in signal order. Dividers at x 204, 452, 808 (y 516 to 652), each with a
small flow arrow at y 526. Module title row: baseline y 530; power switches 26 x 14 at y 518.

| Module | x range | Contents |
|---|---|---|
| LIFT | 28 to 198 | power (40, 518); title x 74; Amount knob centre (100, 582), body 44, ring radius 28; label y 628, value y 643; Lifting meter 150, 556, 6, 54 |
| SOFT CLIP | 210 to 446 | power (222, 518); title x 256; Mix knob centre (284, 582), body 44; "SHAPE" caption centred x 380 y 548; LOW / MID / HIGH buttons 88 x 22 at (336, 556), (336, 582), (336, 608) |
| LIMITER | 458 to 802 | no power switch (always on); title x 470; "STYLE" caption centred x 526 y 548; OPEN / BALANCED / TIGHT / HARD buttons 96 x 21 at (478, 556), (478, 580), (478, 604), (478, 628); divider x 592; "STEREO" caption centred x 700 y 548; Transient knob centre (650, 588), body 36, ring radius 24; Sustain knob centre (750, 588); Link key 689, 578, 22, 20 between them; labels y 630, values y 645 |
| PUNCH | 814 to 972 | power (826, 518); title x 860; Amount knob centre (893, 582), body 44, ring radius 28 |

## 3. Compact view (720 x 236)

![Compact view](layout/layout-compact.png)

No graph. Every parameter is still visible and adjustable.

| Region | Rect | Holds |
|---|---|---|
| Header | 0, 0, 720, 32 | wordmark (x 12, baseline 21), previous (220, 6, 20, 20), preset window (244, 6, 180, 20), next (428, 6, 20, 20), save (452, 6, 20, 20), Delta (540, 6, 52, 20), Full view (598, 6, 20, 20), Bypass (626, 5, 82, 22) |
| Top plate | 8, 38, 704, 100 | loudness, Gain, Output, Character, keys, meters |
| Rack | 8, 146, 704, 82 | Lift > Soft Clip > Limiter > Punch |

**Top plate**

| Item | Rect / position |
|---|---|
| "INTEGRATED" caption | x 20, baseline 55 |
| Integrated value | x 18, baseline 86, 27 high; "LUFS" at x 82 |
| Short / Momentary / True Peak line | x 20, baseline 103: "S −8.7   M −7.9   TP −1.0" |
| Auto Reset | 20, 112, 72, 18 |
| Reset | 96, 112, 46, 18 |
| Divider | x 182, y 46 to 130 |
| Gain knob | centre (232, 80); body 48; ring radius 32; "GAIN +6.40" centred, baseline 128 |
| Output knob | centre (316, 72); body 28; ring radius 18; label y 105, value y 118 |
| Character knob | centre (386, 72); same size |
| True Peak | key 436, 48, 92, 22 |
| Gain Match | key 436, 76, 92, 22 |
| DC Filter | key 436, 104, 92, 22 |
| IN meter | 604, 48, 5, 76 and 611, 48, 5, 76 |
| GR meter | 624, 48, 18, 76; 10 segments |
| OUT meter | 655, 48, 5, 76 and 662, 48, 5, 76; labels IN / GR / OUT at y 133 |

**Rack**: dividers at x 116, 304, 584. Titles baseline y 162; power switches 22 x 12 at y 152.
Knobs: body 22, ring radius 14, centre y 188; label y 212, value y 225.

| Module | Contents |
|---|---|
| LIFT (16 to 112) | power (22, 152); title x 50; Amount knob centre x 52; Lifting meter 84, 176, 5, 28 |
| SOFT CLIP (120 to 300) | power (126, 152); title x 154; Mix knob centre x 152; "SHAPE" centred x 242 y 178; LOW / MID / HIGH 36 x 18 at x 186, 224, 262, y 184 |
| LIMITER (308 to 580) | title x 316; "STYLE" centred x 399 y 178; OPEN / BAL / TIGHT / HARD 40 x 18 at x 316, 358, 400, 442, y 184; Transient knob centre x 510; Link key 530, 180, 16, 16; Sustain knob centre x 564 |
| PUNCH (588 to 704) | power (594, 152); title x 622; Amount knob centre x 624 |

Switching views: the header key in each view. The window keeps its scale and changes base size.

## 4. Every control and where it is

| Control | Parameter ID | Range, default | Full view | Compact view |
|---|---|---|---|---|
| Gain | `gain` | 0 to 20 dB, 0 | hero knob | knob 48 |
| Output | `output` | −20 to 0 dB, −0.10 | small knob, hero | knob 28 |
| Gain Match | `link` | off/on, off | key, hero | key |
| True Peak | `truepeak` | off/on, off | switch, hero | key |
| DC Filter | `dc` | off/on, off | switch, hero | key |
| Character | `character` | 0 to 10, 2.00 | small knob, hero | knob 28 |
| Style | `style` | Open, Balanced, Tight, Hard; Balanced | 4 buttons, Limiter | 4 buttons |
| Lift on, Lift Amount | `liftOn`, `lift` | off; 0 to 10 dB, 0 | power + knob 44 | power + knob 22 |
| Soft Clip on, Mix, Shape | `clipOn`, `clipMix`, `clipShape` | off; 0 to 100 %, 0; Low, Mid, High; Mid | power + knob 44 + 3 buttons | power + knob 22 + 3 buttons |
| Punch on, Punch Amount | `punchOn`, `punch` | off; 0 to 200 %, 0 | power + knob 44 | power + knob 22 |
| Stereo Transient, Sustain, Link | `stereoTransient`, `stereoSustain`, `stereoLink` | 0 to 100 %, 0; link on | knobs 36 + link key | knobs 22 + link key |
| Delta | `delta` | off/on, off | header key | header key |
| Bypass | `bypass` | off/on, off | header key | header key |
| Presets | (not a parameter) | factory + user | header bar | header bar |
| Loudness Auto Reset, Reset | (not parameters) | auto reset on | display panel keys | top plate keys |
| View tab, Peak Labels | (UI state) | History, labels on | display panel | not shown |

## 5. Art the skin designer delivers

Sizes at 1x; deliver PNG at 2x (and SVG where it is vector), each on a transparent background.

| Asset | 1x size | Parts |
|---|---|---|
| Hero knob | 200 x 200 (ring 184, body 128) | static body with shadow; separate pointer or rotating cap layer; value ring track; scale ticks and numbers |
| Small knob | 60 x 60 (body 44) | body, pointer layer, ring track |
| Stereo knob | 50 x 50 (body 36) | same parts |
| Compact knobs | 66 x 66 (Gain), 38 x 38 (28), 30 x 30 (22) | same parts |
| Power switch | 26 x 14 and 22 x 12 | off, on, hover |
| Toggle switch | 44 x 22 | off, on, hover |
| Key | any width, 18 / 20 / 21 / 22 / 24 / 28 high | 9-slice; normal, hover, pressed, on; optional lamp |
| Selector button | 96 x 21, 88 x 22, 40 x 18, 36 x 18 | normal, hover, selected |
| Meter bar | 6 x 244, 5 x 76 | empty track and fill colours (fill is drawn in code) |
| GR meter | 24 x 244 (16 segments), 18 x 76 (10) | segment off and lit |
| Panels | display, hero, rack, top plate | 9-slice backgrounds; graph well (recessed screen) |
| Window background | 1000 x 680 and 720 x 236 | |
| Icons | 14 to 16 | previous, next, save, menu arrow, compact, full, about, reset, link, power, Delta |
| Graph colours | | history: input, output, reduction line, grid, labels; spectrum: four band colours, input dash, output fill; peak label filled and outlined |

The value ring arcs, meter fills, graphs and all numbers are drawn in code from the designer's
colours, so they stay live and sharp.

## 6. What changed from the v2 layout

1. Gain is the one big knob, top right, like the reference screenshot the owner liked. Output is
   now a small knob under it, next to Character.
2. The graph and the loudness numbers share one big panel on the left; the integrated value is
   large at its top.
3. History and Spectrum are two tabs in the same screen (no side-by-side split, no expand). The
   History view keeps four slim band-reduction bars at its right edge, so band reduction is always
   visible.
4. Lift, Soft Clip, Limiter (Style and Stereo) and Punch moved to one rack along the bottom, in
   signal order.
5. True Peak and DC Filter are switches in the hero panel.
