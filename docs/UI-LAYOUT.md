# LufsMaxx layout (v4): positions and sizes only

This file fixes **where everything goes and how big it is**. It does not set the look.
Colours, materials, shadows, fonts, knob art and icons belong to the skin designer.

- Units are base units at 100 % scale (1 unit = 1 px at 100 %). Deliver art at **2x**.
- Rects are `(x, y, width, height)` from the top-left of the window. A "centre" is a knob's
  centre point. A "baseline" is the y of a text's baseline. A knob's **body** is given as a
  **diameter**; its value **ring** as a **radius** (as in the JSON: `body_d`, `ring_r`).
- The wireframes are grey on purpose. Blue text in them is notes, not design.
- Redraw them: `python3 docs/layout/make_layout.py`. It writes the PNGs and SVGs below, plus
  `rects-full.json`, `rects-spectrum.json` and `rects-compact.json`: one entry per panel and per
  control, readout and value window, with its rect and extras (centre, ring radius, baselines,
  widest value, notes).
- The script also runs a layout check. It reports 0 issues for all three views. It checks:
  - text and controls that overlap;
  - items that leave their panel (everything stays 2 units in from the panel edge);
  - flow marks that touch a panel;
  - key and selector labels closer than 8 units (compact 6) to the key edge, or closer than 4 to
    a lamp;
  - items on one line closer than their minimum gap: preset caption > name (8), modified dot >
    divider (8, compact 6), one loudness unit > the next value (16), the IN and OUT bars > the
    shared ruler (4), OUT > the fader cap (8), frequency-axis labels (10);
  - lines that move (the ceiling line) crossing any text anywhere on their travel;
  - text below the minimum size (8 full, 7 compact).

  Text is measured with the real Inter fonts. Every text with a digit is measured and drawn in
  tabular figures, and every live value is measured at its widest value, so the check covers the
  worst case.
- Every number here comes from that script. Change both together.
- The shipped Ember look moved some items. Example: in the compact header the code puts Delta,
  Full view, About and settings and Bypass a few units further right (About and settings at x 680,
  not 668). Where this file and the code differ, the code is the current design
  (`docs/EMBER.md`).
- Behaviour (history drawing, spectrum maths, peak labels, presets menu, meters, tooltips) is in
  `docs/UI-SPEC.md` sections 8 to 13. Where v4 changes a behaviour, the note at the top of
  UI-SPEC.md says so.
- The drawings show example values. Not the defaults: Gain +6.40 dB, GR 3.4 dB, Output −1.00 dB
  in the full view (the compact view shows the default −0.10 dB), **True Peak on**, **Lift on at
  +3.0 dB**, **Soft Clip on at Mix 50 %**, **Stereo Transient 20 % / Sustain 40 %**, Punch Amount
  40 %, and the preset "Transparent Ceiling" (category TRANSPARENT, the widest case) marked
  modified. Punch is drawn **off**, which is its default, to show the switched-off (dimmed) state.
  Everything else is at its default.

| View | Base size | Wireframe | Rects |
|---|---|---|---|
| Full | 1120 x 720 | `docs/layout/layout-full.png` | `docs/layout/rects-full.json` |
| Full, MULTIBAND expanded | display panel only (16, 56, 528, 472) | `docs/layout/layout-spectrum.png` | `docs/layout/rects-spectrum.json` |
| Compact | 780 x 256 | `docs/layout/layout-compact.png` | `docs/layout/rects-compact.json` |

![Full view](layout/layout-full.png)

## 1. Brief for the skin designer

1. Keep every rect in this file. Art may spill up to 4 units past a rect for shadow or glow, but
   the hit area is the rect. Shared lines (section 2) must stay shared.
2. **Three knob tiers, no others.**
   - Gain is the hero (body diameter 120, ring radius 84) and the most detailed object.
   - Character is tier 2 (body diameter 60, ring radius 40).
   - Every module knob, the two Stereo knobs included, is tier 3 (body diameter 38, ring radius
     26).
   - **Output is a vertical fader**, not a knob.
3. Every control needs: normal, hover, pressed or dragging, on and off (keys, switches),
   disabled. This is the rule for every asset in section 6. A module switched off dims its knob
   and footer, but they stay usable. Peak Labels and Recovery are drawn disabled while MULTIBAND is
   expanded (Peak Labels keeps its on/off state under the dimming). Bypass dims everything else.
4. The Output fader cap has one extra state, **following Gain**: while Gain Match is on, turning
   Gain moves the cap, and the cap shows that it is being moved for the user.
5. Every option of a selector (Style: 4, Soft Clip Shape: 3) is its own button, so each one shows
   its own tooltip. Selectors never sit in a knob row: they sit in a footer row or under Character.
6. **Selector buttons fit their word, and are one height.** Full view: 42 wide for short words
   (OPEN, TIGHT, HARD, LOW, MID, HIGH), 60 for BALANCED, all **20 high**. Compact: 34 and 52, all
   16 high. Every key and button label keeps at least 8 units (compact 6) from the key edge, and 4
   from a lamp.
7. **One module anatomy** in the bottom band: power switch at the top left, title beside it, one
   knob on the shared knob line, label and value under it, one footer row (an activity meter or a
   selector). Stereo uses the same lines without a power switch (it is part of the limiter).
8. The grey chevrons and the dashed wire in the gutters show the signal path. The thin bracket
   inside the tower joins LIMITER and STEREO as one stage, so the Soft Clip chevron enters the
   limiter. Restyle them if you like, but keep them quiet, and keep the chevrons and the wire in the
   gutters.
9. Text: smallest size 8 units in the full view, 7 in the compact view. Numbers in a fixed-width
   (tabular) figure style. **Every live value is laid out for its widest value** (section 5), so
   nothing moves or clips as the numbers change.
10. Original look only. Do not copy iZotope Ozone/Maximizer, the owner's reference screenshot, or
    any other product's art, colours or layout details.
11. Scale range: the full view **75 % to 200 %**, the compact view **100 % to 200 %**. The 8-unit
    text must still read at 75 % (6 px). Everything must stay sharp at 200 %. Switching to compact
    keeps the scale but clamps it to at least 100 % (7-unit text never drops below 7 px).
    Switching back to full restores the scale the full view had before.
12. **Two rule styles, two meanings.** A solid rule starts a new stage (in the tower: Gain |
    Limiter). A dashed rule is a section inside the same stage (Limiter: Character, Style |
    Stereo; the same in the compact LIMITER panel). No other separator styles.

## 2. Full view (1120 x 720)

### Grid

- 8-unit steps. 16 outer margin, 16 gutters, 16 padding inside panels.
- Header 0 to 40. Top band y 56 to 528. Bottom band y 544 to 704.
- Columns:
  - **C1** x 16 to 544: display panel over Lift (16 to 272) and Soft Clip (288 to 544), two equal
    256-wide cards.
  - **C2** x 560 to 864: the tower, through both bands.
  - **C3** x 880 to 1104: meters over Punch.

| Shared line | Position | Used by |
|---|---|---|
| Caption row | baseline 80 | INTEGRATED, SHORT-TERM, MOMENTARY, TRUE PEAK MAX, METERS title |
| Loudness values | baseline 116 | Integrated value and the three stats |
| History title row | y 128 to 148, baseline 142 | HISTORY title, Peak Labels, Recovery |
| Meter scale | y 104 to 440, labelled rows at 104 / 188 / 272 / 356 / 440 | IN, OUT and the Output fader travel on one dBFS ruler; GR on its own scale on the same rows |
| Label row | baseline 462 | CHARACTER, GR, IN, OUT, OUTPUT |
| Value row | baseline 476 | Character value, GR value, Output value |
| Key row | y 490 to 510 (centre 500) | Style buttons, True Peak |
| Band gutter centre | y 536 | tower dashed divider, flow wire, Punch-to-Output chevron |
| Module title row | switches y 560 to 574, titles baseline 571 | LIFT, SOFT CLIP, STEREO, PUNCH; flow chevrons centred y 567 |
| Module knob line | centre y 610 | Lift Amount, Mix, Transient, Sustain, Punch Amount |
| Module label / value | baselines 644 / 658 | under every module knob |
| Module footer | y 666 to 686, text baseline 678.9 | LIFTING, SHAPE, LINK, CATCH |
| Tower axis | x 712 | Gain, Character, the Style buttons, Link |
| Meters axis | x 992 | the shared IN/OUT ruler, True Peak, Punch Amount, Punch-to-Output chevron |

### Regions and signal order

| Region | Rect | Holds |
|---|---|---|
| Header | 0, 0, 1120, 40 | wordmark, brand, presets, Delta, view switch, About, Bypass |
| Display panel | 16, 56, 528, 472 | loudness, History, MULTIBAND (always on) |
| Tower | 560, 56, 304, 648 | GAIN (+ DC Filter, Gain Match) > LIMITER (Character, Style) > STEREO |
| Meters panel | 880, 56, 224, 472 | GR, then IN and OUT on one ruler, the Output fader, True Peak |
| Lift | 16, 544, 256, 160 | pre stage 1 |
| Soft Clip | 288, 544, 256, 160 | pre stage 2 |
| Punch | 880, 544, 224, 160 | post stage |
| Corner resizer | 1104, 704, 16, 16 | in the window margin, below Punch's corner; three short diagonal lines |

Signal order: **Gain > DC Filter > Lift > Soft Clip > Limiter (Character, Style, Stereo) >
Punch > Output (+ True Peak)**. It reads as:

1. Gain at the top of the tower, DC Filter right under it.
2. The wire from DC Filter down the left gutter and along the band gutter into Lift.
3. Left to right along the bottom band: Lift, Soft Clip, then into the limiter: the Soft Clip
   chevron enters the bracket that joins LIMITER (Character, Style) and STEREO, one stage. Then
   Punch.
4. Up into the meters and the Output fader.

### Type scale (full view)

| Size | Weight | Used for |
|---|---|---|
| 34 | light | Integrated value |
| 18 | bold, spacing 3 | wordmark |
| 16 | regular | Short-term, Momentary, True Peak Max values |
| 17 | regular | Gain value |
| 16 | semibold | band cell values, MULTIBAND expanded |
| 13 | semibold | band cell values |
| 12 | semibold, spacing 2.5 | GAIN label |
| 12 | semibold | GR value |
| 12 | regular | preset name |
| 11 | regular | Character value, Output value |
| 11 | semibold | Integrated "LUFS" |
| 10 | bold, spacing 1.5 | panel and module titles |
| 10 | regular | module knob values |
| 8.5 | semibold | INTEGRATED caption, Character and module knob labels |
| 8.5 | regular | Gain scale numbers |
| 8 | bold | band names, preset category caption |
| 8 | semibold | captions, brand, key and button labels, meter labels, stat units, crossover labels, peak label pills, MULTIBAND "dB" |
| 8 | regular | graph and meter scales, other axis labels, footer values, "fast" / "slow", IN over readout |

### Header (0, 0, 1120, 40)

Every key is 24 high at y 8.

| Item | Rect / position | Notes |
|---|---|---|
| Wordmark "LUFSMAXX" | x 16, baseline 27 | 18 high, bold, letter spacing 3; about 123 wide |
| "ANYMEANS" | x 176, baseline 27 | 8 high, letter spacing 2; about 61 wide |
| Previous preset | 404, 8, 24, 24 | icon key |
| Preset window | 432, 8, 256, 24 | centred on the window centre x 560. See the parts below this table. Click anywhere opens the preset menu |
| Next preset | 692, 8, 24, 24 | icon key |
| Save preset | 720, 8, 24, 24 | icon key; factory presets open Save As |
| Delta | 896, 8, 72, 24 | key with lamp; starts on the METERS title x |
| Compact view | 976, 8, 24, 24 | icon key; switches to the compact view |
| About and settings | 1004, 8, 24, 24 | icon key (gear); opens the About and settings panel |
| Bypass | 1036, 8, 68, 24 | pill key: power icon + "BYPASS"; ends on the right margin |

Preset window parts (drawn with the widest factory case, "TRANSPARENT" / "Transparent Ceiling"):
- Category caption: x 444, baseline 24, 8 high, bold, letter spacing 1. Its slot is as wide as the
  widest category, TRANSPARENT (70 units, to x 514). Categories: START, TRANSPARENT, LOUD,
  CHARACTER, DELIVERY, USER.
- Name: x 522 (8 after the caption slot), baseline 24.5, 12 high. **At most 120 wide**: a longer
  name truncates with an ellipsis, so the modified dot always fits. "Transparent Ceiling" is
  110.6 wide.
- Modified dot: radius 3, centred 7 after the name's end, y 20.5. It keeps at least 8 before the
  divider.
- Divider: x 660, y 13 to 27.
- Menu chevron: centred on x 674.

### Display panel (16, 56, 528, 472)

**Loudness head**

Every loudness value is right-aligned in a slot as wide as its widest value, "−00.0", so the
unit never moves. Each stat's unit sits 4 after its value, and about 18 clear of the next value,
so "−13.8 LUFS" and "−12.9 LUFS" read as two readouts.

| Item | Rect / position | Notes |
|---|---|---|
| "INTEGRATED" caption | x 32, baseline 80 | 8.5 high |
| Integrated value | right-aligned at x 127.1 (slot from x 30), baseline 116; readout rect 32, 73, 132.1, 43 | 34 high, light. "LUFS" (11 high) from x 133.1. "--" before anything is measured |
| Divider | x 174, y 71 to 116 | centred between Integrated's "LUFS" (ends x 164.1) and Short-term |
| Short-term | readout 184, 73, 70.1, 43 | caption x 184, baseline 80. Value 16 high, right-aligned at x 229.8, baseline 116. "LUFS" (8 high) from x 233.8 |
| Momentary | readout 272, 73, 70.1, 43 | same rows. Value right-aligned at x 317.8; "LUFS" from x 321.8 |
| True Peak Max | readout 360, 73, 77.7, 43 | same rows; the caption is the widest part. Value right-aligned at x 405.8; "dBTP" from x 409.8 |
| Auto Reset | 448, 72, 80, 20 | key with lamp, on by default |
| Reset | 448, 96, 80, 20 | key with reset icon |

**History**

| Item | Rect / position | Notes |
|---|---|---|
| "HISTORY" title | x 32, baseline 142 | 10 high, bold |
| Peak Labels | 128, 128, 88, 20 | key with lamp, on by default. A History option, so it sits right after the title |
| Recovery | indicator 367.7, 135, 159.7, 9; segment row 448, 135, 56, 6 | read-only. See the parts below this table |
| History well | 32, 152, 496, 172 | recessed screen |
| Plot | 64, 160, 456, 160 | x 64 to 520, y 160 to 320; 8 s, newest at the right. The 0 dB line sits 8 below the well top, so the "0" label and the resting reduction line have room |
| dB grid lines | 0 at y 160; −3 at 180; −6 at 200; −9 at 220; −12 at 240; −18 at 260; −24 at 280; −30 at 300; −36 is the bottom edge, 320 | two slopes, lines 20 apart: 0 to −12 dB is the top half, −12 to −36 dB the bottom half. 0 and −12 solid, 1.2 wide; the rest dashed 3/3 |
| dB labels | right-aligned at x 58, baseline = line y + 3 | 8 high: 0, −3, −6, −9, −12, −18, −24, −30. The MULTIBAND plot below uses the same gutter |
| Ceiling line | dashed 6/3, full plot width, at the Output level | **the Output ceiling**: it moves with the Output fader. −1.0 dB here, so y 166.7. Its tooltip names it; the PNG notes name it too |
| Peak labels | pill 30 x 13, radius 3, hanging 9 below its peak on a leader; dot radius 2 on the peak; text 8 high, semibold | see the rules below this table |

Recovery parts, all on baseline 142, 8 high:
- "RECOVERY" caption at x 367.7, "fast" at x 427.8, "slow" at x 510.
- Five segments, each 10 x 6, 1.5 apart, from x 448.
- Segments light from the fast end up to `MeterFrame::speed`. The drawing shows speed 0.3, so 2
  are lit.
- Not draggable. Hover area = the indicator rect 367.7, 135, 159.7, 9 (tooltip only).

Drawing order in the History well:
1. Input level fill, from the bottom.
2. Output level fill, from the bottom.
3. The dB grid, as a low-contrast overlay, so every line crosses the whole plot.
4. Output line, then the reduction line (from the top).
5. Ceiling line.
6. Peak labels.

Peak label rules (UI-SPEC 8):
- Filled = the deepest reduction in a 2.5 s stretch. Outlined = the lightest.
- A pill is skipped if it would overlap another pill (4 units padding) or cross the reduction
  trace.
- A lightest pill also needs 48 units, centre to centre, from every other pill.
- In the drawing: deepest at x 222 (−7.0) and x 356 (−7.5); lightest at x 166 (−5.4) and
  x 298 (−4.8).

**MULTIBAND (always on)**

| Item | Rect / position | Notes |
|---|---|---|
| "MULTIBAND" title | x 32, baseline 346 | 10 high, bold |
| "GAIN REDUCTION PER BAND" | x 128, baseline 346 | 8 high caption; same x as Peak Labels |
| Expand | 508, 332, 20, 20 | icon key: gives MULTIBAND the whole graph area (section 3) |
| Multiband well | 32, 356, 496, 156 | recessed screen |
| Frequency axis | x 64 to 520, log 20 Hz to 20 kHz | the same x as the History plot. x = 64 + log10(f / 20) / 3 x 456. Crossovers at x 182.8 (121 Hz), 343.3 (1.4 kHz), 448.9 (6.8 kHz) |
| Band cells | row 64, 360, 456, 30 | over the plot, one cell per band, 1 unit in from each crossover. See the cell table below |
| "dB" | right-aligned at x 58, baseline 385 | 8 high, semibold: the unit of the cell values, in the label gutter on their baseline |
| Spectrum plot | 64, 392, 456, 102 | y 392 to 494; one dB scale, 0 to −48 dB, 2.125 per dB. See the drawing order below |
| dB lines | dotted, at −12 (y 417.5), −24 (y 443), −36 (y 468.5) | labels 8 high, right-aligned at x 58, baseline = line y + 3: the same left gutter as History, so no label sits on the traces |
| Reduction lids | 64, 392, 456, 25.5 (the 0 to 12 dB range) | one per cell, at the cell's x. A lid hangs from 0 dB (y 392) by the band's reduction, on the plot's own dB scale, so 12 dB reaches the −12 line (y 417.5). Translucent fill drawn above the traces, plus a solid 2-unit edge line |
| Frequency grid | none at this height | the cells and the crossover lines structure the plot. The expanded view adds a faint grid (section 3) |
| Crossover lines | dashed, x 182.8 / 343.3 / 448.9, y 391 to 494 | |
| Axis labels | baseline 506, 8 high | "20" from x 64; "20k" right-aligned at x 520; "121 Hz", "1.4 kHz", "6.8 kHz" centred under their lines, semibold |

| Band cell | Rect | Centre x |
|---|---|---|
| LOW | 65, 360, 116.8, 30 | 123.4 |
| LOW MID | 183.8, 360, 158.4, 30 | 263.0 |
| HIGH MID | 344.3, 360, 103.7, 30 | 396.1 |
| HIGH | 449.9, 360, 69.1, 30 | 484.5 |

Each cell shows two lines, both centred on the cell:
- the band name, 8 high, bold, baseline 371;
- the live reduction, 13 high, semibold, baseline 385, laid out for "−00.0", from
  `MeterFrame::bandReductionDb[b]`.

Drawing order in the spectrum plot:
1. Output spectrum as a filled area.
2. Between the input and the output trace, **one "taken away" fill**, the same for every band and
   the same as the legend swatch (section 3). It shows the amount; the cells and crossover lines
   above it say which band took it. The bands overlap a little at the crossovers, so the fill's
   depth blends instead of stepping.
3. Dotted dB lines (and, expanded, the frequency grid), as a low-contrast overlay.
4. Output line, then the input as a dashed line.
5. Reduction lids.
6. Crossover lines, then the cells and all labels.

### Tower (560, 56, 304, 648)

Above the dashed divider, Gain, Character and the Style buttons are centred on the tower axis
x 712. DC Filter and Gain Match sit either side of it. Titles and rules start at x 576. The solid
rule (y 344) starts a new stage; the dashed divider (y 536) is a section inside the limiter
(section 1, item 12).

| Item | Rect / position | Notes |
|---|---|---|
| **Gain knob** | centre (712, 180); body diameter 120; value ring radius 84, 4 wide; rect 628, 96, 168, 168 | the hero |
| Gain scale | major ticks at radius 89 to 96 at 0 / 5 / 10 / 15 / 20 dB; minor ticks at radius 90 to 93 at every dB; numbers 0 / 5 / 10 / 15 / 20 at radius 105, 8.5 high | |
| "GAIN" label | centred x 712, baseline 274 | 12 high, letter spacing 2.5 |
| Gain value | centred x 712, baseline 296 | 17 high, "+6.40 dB"; value window 667.1, 281, 89.8, 18 (laid out for "+20.00 dB"); double-click to type |
| DC Filter | 600, 308, 104, 24 | key with lamp. Left of the axis: the side the wire leaves from (Gain > DC Filter > Lift). Port dot at (600, 320) |
| Gain Match | 720, 308, 104, 24 | key with lamp. While on, turning Gain moves Output the other way |
| Rule | solid, y 344, x 576 to 848 | a new stage: ends the Gain group, starts the Limiter |
| "LIMITER" title | x 576, baseline 367 | 10 high, bold |
| Character knob | centre (712, 418); body diameter 60; ring radius 40, 3 wide; rect 672, 378, 80, 80 | tier 2 |
| "LOUD" / "SMOOTH" | baseline 446; LOUD right-aligned at x 666, SMOOTH from x 758 | 8 high, 6 outside the ring ends |
| "CHARACTER" label / value | centred x 712, baselines 462 / 476 | 8.5 high / 11 high, "2.00"; value window 694.3, 466, 35.5, 13 (laid out for "10.00") |
| Style buttons | 20 high at y 490, 2 apart: OPEN 616 (42 wide), BALANCED 660 (60), TIGHT 722 (42), HARD 766 (42) | row 616, 490, 192, 20. The buttons are centred on the Character axis x 712 |
| "STYLE" caption | x 578.3, baseline 502.9 | 8 high; hangs to the left of the buttons, right edge x 608 (8 before OPEN) |
| Divider | dashed 4/3, y 536, x 576 to 848 | on the band gutter centre; a section inside the same stage (Limiter: Character, Style \| Stereo) |
| Limiter bracket | line x 568 from y 363 (the LIMITER title's middle) to y 567 (the STEREO title's middle), with 4-unit ticks in to x 572 at both ends; entry tick x 562 to 568 at y 567 | 1.2 wide, solid, quiet. It joins LIMITER and STEREO as one stage; the Soft Clip chevron (552, 567) points into it |
| "STEREO" title | x 576, baseline 571 | no power switch (Stereo is part of the limiter) |
| Transient knob | centre (664, 610); body diameter 38; ring radius 26 | label "TRANSIENT" baseline 644, value baseline 658; value window 646, 648, 36, 13 (laid out for "100 %") |
| Sustain knob | centre (760, 610); same size | label "SUSTAIN" 644, value 658; value window 742, 648, 36, 13 |
| Link | 684, 666, 56, 20 | key with lamp, on by default. Brackets from x 664 and x 760 (from y 664) down to y 676 and in to the key (x 680 and x 744) |

### Meters panel (880, 56, 224, 472)

Left to right: **GR | IN · ruler · OUT | Output fader**.
- GR is the limiter's own measure (0 to −12 dB of reduction), so it stands apart on the left, next
  to the limiter tower, with its own ruler on its left.
- IN and OUT are a pair on **one dBFS ruler** (0 to −20 dB, the fader's ruler too), drawn once
  between them. 0 dBFS is the top row on both, so a louder signal always draws taller.
- The Output fader sits directly right of OUT.

Every scale uses the same five labelled rows (y 104, 188, 272, 356, 440); labels are 8 high,
baseline = row y + 3.

| Item | Rect / position | Notes |
|---|---|---|
| "METERS" title | x 896, baseline 80 | 10 high, bold |
| GR meter | 916, 104, 28, 336 | 24 segments (0.5 dB each), 11.92 high, 2 apart, 2 in from each side; fills from the top; total reduction (`MeterFrame::totalReductionDb`). Own scale 0 / −3 / −6 / −9 / −12 dB, right-aligned at x 912. Click clears it |
| IN meter | bars 964, 104, 6, 336 and 973, 104, 6, 336 | `MeterFrame::inputPeak`, which is after Gain. On the shared ruler: 0 dBFS at y 104, −20 at y 440 (16.8 per dB). Peak-hold line. A level above 0 dBFS fills the bar to the top; how far over shows in the over readout. Click clears the holds and the readout |
| IN over readout | centred on x 971.5, baseline 99, 8 high; window 958.1, 91, 26.9, 11 (laid out for "+00.0") | the highest post-Gain peak above 0 dBFS, held ("+2.4" here); reads "0.0" while nothing went over. Level with OUT's over lamp. A readout, not typeable |
| Shared ruler | labels 0 / −5 / −10 / −15 / −20 centred on x 992, between the IN and OUT bars (at least 4 clear of each) | the one dBFS ruler for IN, OUT and the Output fader. No ticks |
| OUT meter | bars 1005, 104, 6, 336 and 1014, 104, 6, 336 | the final output, on the shared ruler. Peak-hold line. Over lamp 1005, 94, 15, 5: lights above 0 dBFS and holds until clicked. Click clears the lamp and the holds |
| **Output fader** | track 1050, 96, 4, 352; cap 36 x 16 centred on x 1052; hit rect 1034, 96, 36, 352 | 14 right of the OUT bars. See the gestures below this table |
| Ceiling line | dashed 2/2, from x 1003 (2 before the OUT bars) to the cap's left edge (x 1034), at the cap centre y | joins the cap to the OUT level it sets; y 120.8 here (−1.00 dB) |
| Labels | baseline 462, 8 high, centred: GR x 930, IN x 971.5, OUT x 1012.5, OUTPUT x 1052 | |
| GR value | centred x 930, baseline 476 | 12 high, semibold, "−3.4"; rect 910.9, 465, 38.3, 14 (laid out for "−00.0"). A readout, not typeable |
| Output value | centred x 1052, baseline 476 | 11 high, "−1.00 dB"; value window 1022.2, 466, 59.5, 13 (laid out for "−20.00 dB") |
| True Peak | 944, 490, 96, 20 | key with lamp; centred under the IN/OUT pair on x 992; same row as Style |

Output fader:
- Travel: cap centre at y 104 = 0 dB down to y 440 = −20 dB, on the shared ruler. That is 336
  units, 16.8 per dB.
- Drag. Shift = fine (0.01 dB).
- Double-click the cap = default (−0.10 dB). Double-click the value = type a value.
- While Gain Match is on, the cap shows the **following Gain** state.

The drawing: OUT reads −4.0 dB between peaks with its holds at the −1.0 dB ceiling, GR −3.4, so IN
reads −0.6 dBFS now and its held peak went +2.4 dB over.

### Bottom band (y 544 to 704)

Shared anatomy:
- Power switch 26 x 14 at (panel x + 16, 560). Title at panel x + 50, baseline 571.
- Knob centre on y 610, body diameter 38, ring radius 26, centred in its card. Label baseline 644
  (8.5 high). Value baseline 658 (10 high).
- Footer row y 666 to 686, text baseline 678.9, centred on the knob.
- A footer activity meter: caption 8 left of the bar, value 8 right of it. The group is laid out
  for the widest value, so the bar never moves.
- Lift and Soft Clip are two equal 256-wide cards (C1 split in two). Punch is 224 wide: the meters
  column sets its width.

| Module | Rect | Contents |
|---|---|---|
| LIFT | 16, 544, 256, 160 | see below |
| SOFT CLIP | 288, 544, 256, 160 | see below |
| STEREO | in the tower, see above | same lines, no power switch |
| PUNCH | 880, 544, 224, 160 | see below |

LIFT:
- Power 32, 560, 26, 14. Title x 66.
- Amount knob centre (144, 610): "AMOUNT" / "+3.0 dB". Value window 120, 648, 48, 13 (laid out for
  "+10.0 dB").
- Footer: "LIFTING" caption, right edge x 105. Bar 113, 673, 64, 6: `MeterFrame::liftDb`, 0 to
  10 dB, fills left to right. Value from x 185 (laid out for "+10.0 dB").

SOFT CLIP:
- Power 304, 560, 26, 14. Title x 338.
- Mix knob centre (416, 610): "MIX" / "50 %". Value window 398, 648, 36, 13 (laid out for
  "100 %").
- Footer: "SHAPE" caption from x 312, right edge x 343. Buttons 42 x 20 at y 666, 2 apart: LOW
  351, MID 395, HIGH 439. The buttons are centred on x 416; the caption hangs 8 to their left.

PUNCH (drawn off):
- Power 896, 560, 26, 14. Title x 930.
- Amount knob centre (992, 610), on the meters axis: "AMOUNT" / "40 %". Value window 974, 648,
  36, 13 (laid out for "200 %").
- Footer: "CATCH" caption, right edge x 954. Bar 962, 673, 56, 6: `MeterFrame::catchReductionDb`,
  0 to 6 dB (the bar stops at 6). Value from x 1026, laid out for "−00.0 dB": the number is not
  clamped, because the catch limiter can take more than 6 dB.
- While Punch is off, the knob and the footer dim, CATCH reads 0.0 dB and the bar is empty.

### Flow marks (in the gutters, never touching a panel)

| Mark | Position | Shape |
|---|---|---|
| Lift > Soft Clip | centre (280, 567) | right chevron, 4 wide, 8 high |
| Soft Clip > Limiter | centre (552, 567) | right chevron, pointing into the limiter bracket (tower section) |
| Limiter (Stereo) > Punch | centre (872, 567) | right chevron |
| Punch > Output | centre (992, 536) | up chevron, 8 wide, 4 high |
| Gain / DC Filter > Lift | see below | dashed wire |

The wire, 1.2 wide, dashed 5/3:
1. Starts at a port dot (radius 2.4) on DC Filter's left edge, (600, 320).
2. Runs left to (552, 320), out of the tower.
3. Runs down the display | tower gutter to (552, 536).
4. Runs left along the band gutter to (149, 536).
5. Direction chevrons: down at (552, 428), left at (348, 536), and down at (144, 536), above the
   Lift knob.

The wire and the limiter bracket never cross: the wire stays in the gutters; the bracket is inside
the tower, 16 to the right.

## 3. MULTIBAND expanded (spectrum view)

![MULTIBAND expanded](layout/layout-spectrum.png)

The expand key gives MULTIBAND the whole graph area of the display panel (same rect 16, 56,
528, 472). The loudness head does not move. History folds to its title row.

| Item | Rect / position | Notes |
|---|---|---|
| Loudness head | as in section 2 | unchanged |
| History title row | as in section 2 | Peak Labels and Recovery stay in place, drawn disabled at 45 % opacity. Peak Labels keeps its state (drawn on here, as in the default view); Recovery is unlit |
| Rule | y 152, x 32 to 528 | replaces the History well |
| "MULTIBAND" title | x 32, baseline 170 | |
| Legend | baseline 170, from x 128 | see the parts below this table |
| Restore | 508, 156, 20, 20 | icon key: back to History + MULTIBAND |
| Multiband well | 32, 180, 496, 332 | |
| Band cells | row 64, 184, 456, 36 | same x, widths and centres as the default view; name baseline 196 (8 high), value baseline 214 (16 high, semibold) |
| "dB" | right-aligned at x 58, baseline 214 | as in section 2, on the cells' value baseline |
| Spectrum plot | 64, 222, 456, 272 | y 222 to 494; 0 to −48 dB, 5.67 per dB |
| Reduction lids | 64, 222, 456, 68 (the 0 to 12 dB range) | hang from y 222; 12 dB reaches the −12 line (y 290) |
| dB lines | dotted at −12 (y 290), −24 (y 358), −36 (y 426) | labels as in section 2: right-aligned at x 58 in the left gutter, baseline = line y + 3 |
| Frequency grid | 50, 100, 200, 500, 1k, 2k, 5k, 10k Hz at x 124.5, 170.2, 216, 276.5, 322.2, 368, 428.5, 474.2 | faint lines, above the fills; drawn fainter than the dashed crossover lines |
| Crossover lines | dashed, same x, y 221 to 494 | |
| Axis labels | baseline 506 | see the list below this table |

Legend parts (lines at baseline − 3; swatches 12 x 8, y 163 to 171):
- Dashed line, 14 wide, from x 128, then "IN" at x 146.
- Solid line from x 167.3, then "OUT" at x 185.3.
- "Taken away" swatch at x 216.6, then "TAKEN AWAY" at x 232.6. The swatch is the same fill as
  the gap in every band: one fill, one meaning (the amount taken away).
- Lid swatch (translucent fill with its 2-unit edge line) at x 306.4, then "LID" at x 322.4.

Axis labels: 20, 50 (x 124.5), 121 Hz, 200 (x 216), 500 (x 276.5), 1.4 kHz, 6.8 kHz, 20k. Rule:
the ends and the crossover labels are placed first; a decade label is left out if it would come
within 10 units of another label. So 100, 1k, 2k, 5k and 10k are left out (2k would sit about 5
units from "1.4 kHz", 10k about 3 from "6.8 kHz"; 200 keeps 11 from "121 Hz"). Their grid lines stay.

Same drawing and drawing order as the default MULTIBAND well, taller. The values stay in the
cells in both states (UI-SPEC 9 put them under the lid edge; v4 moves them into the cells).

## 4. Compact view (780 x 256)

![Compact view](layout/layout-compact.png)

No graph. Every parameter and every on/off stays visible and adjustable.

### Grid

- 8 margin, 8 gutters, 8 padding. Header 0 to 32. Top band y 40 to 148. Bottom band y 156 to 248.
- Five columns. The **module row (Lift > Soft Clip > Stereo > Punch) runs in signal order**, with
  the meters at the end. In the top band, Gain comes first and loudness sits next to it as the
  main readout; the limiter and the band reduction follow.
- K1, K2 and K4 are equal, **128 wide**, on the 8-unit grid. K3 (the limiter) is 184; K5 (the
  meters) is 164.

| Column | x | Top band | Bottom band |
|---|---|---|---|
| **K1** | 8 to 136 | GAIN (+ DC Filter, Gain Match) | LIFT |
| **K2** | 144 to 272 | loudness | SOFT CLIP |
| **K3** | 280 to 464 | LIMITER: Character, Style, then STEREO (one panel, full height) | (same panel) |
| **K4** | 472 to 600 | MULTIBAND band rows | PUNCH |
| **K5** | 608 to 772 | METERS + Output fader (one panel, full height) | (same panel) |

- Knob tiers:
  - Gain: body diameter 38, ring radius 26, 3 wide. The same art as the full-view tier 3.
  - Character: body diameter 26, ring radius 18.
  - Module and Stereo knobs: body diameter 20, ring radius 14.
  - Compact Character and module rings are 2.5 wide.
- Keys have no lamps here: they show their state by fill.
- Selector rows have no caption. Each button keeps its tooltip.

| Shared line | Position | Used by |
|---|---|---|
| Caption row | baseline 56 | INTEGRATED (caption); LIMITER and MULTIBAND (bold titles) |
| Top knob line | centre y 80 | Gain, Character |
| Band rows | baselines 86.5 / 102.5 / 118.5 / 134.5 (16 apart); scale header 70.5 | LOW, LOW MID, HIGH MID, HIGH |
| Top label-value line | baseline 118.5 | "GAIN +6.40 dB", "CHARACTER 2.00", the HIGH MID band row |
| Top key row | y 124 to 140, text baseline 134.5 | DC Filter, Gain Match, Auto Reset, Reset, Style buttons, the HIGH band row |
| Band gutter centre | y 152 | LIMITER dashed divider, Gain-to-Lift chevron |
| Module title row | switches y 164 to 176, titles baseline 173 | LIFT, SOFT CLIP, STEREO, PUNCH; chevrons centred y 170 |
| Module knob line | centre y 195 | Lift, Mix, Transient, Sustain, Punch |
| Module label-value line | baseline 218 | "AMOUNT +3.0 dB" lines; also the GR and Output values |
| Module footer | y 224 to 240, text baseline 234.5 | LIFTING, SHAPE, LINK, CATCH, True Peak |
| Meter scale | y 56 to 184, labelled rows at 56 / 120 / 184 | GR; IN, OUT and the Output fader on one ruler |
| Limiter axis | x 372 | Character, the Style buttons, Link |

| Region | Rect | Holds |
|---|---|---|
| Header | 0, 0, 780, 32 | wordmark, brand, presets, Delta, view switch, About, Bypass |
| GAIN | 8, 40, 128, 108 | Gain, DC Filter, Gain Match |
| Loudness | 144, 40, 128, 108 | loudness numbers, Auto Reset, Reset |
| LIMITER | 280, 40, 184, 208 | Character, Style, then STEREO |
| MULTIBAND | 472, 40, 128, 108 | four band rows |
| METERS | 608, 40, 164, 208 | GR, IN, OUT, Output fader, True Peak |
| Lift | 8, 156, 128, 92 | |
| Soft Clip | 144, 156, 128, 92 | |
| Punch | 472, 156, 128, 92 | |
| Corner resizer | 772, 248, 8, 8 | in the window margin, below the METERS panel's corner; three short diagonal lines |

### Type scale (compact view)

| Size | Weight | Used for |
|---|---|---|
| 28 | light | Integrated value |
| 13 | bold, spacing 2 | wordmark |
| 9.5 | regular | preset name |
| 9 | medium | Gain value |
| 8.5 | medium | Character value |
| 8.5 | semibold | band values, GR value |
| 8.5 | regular | Output value |
| 8 | medium | module and Stereo values |
| 8 | regular | S / M / TP values |
| 7.5 | bold | LIMITER, MULTIBAND, STEREO and module titles |
| 7.5 | semibold | GAIN label, "LUFS", Delta and Bypass labels |
| 7 | bold | band names, meter labels, S / M / TP letters |
| 7 | semibold | captions (INTEGRATED), brand, knob labels, key and button labels, LOUD / SMOOTH, band "dB" |
| 7 | regular | meter scales, footer values, band scale "0" / "−12", IN over readout |

### Header (0, 0, 780, 32)

| Item | Rect / position | Notes |
|---|---|---|
| Wordmark | x 8, baseline 21 | 13 high, letter spacing 2; about 88 wide |
| "ANYMEANS" | x 112, baseline 21 | 7 high, letter spacing 1.5; about 52 wide |
| Previous preset | 282, 6, 20, 20 | |
| Preset window | 306, 6, 168, 20 | centred on x 390. See the parts below this table |
| Next preset | 478, 6, 20, 20 | |
| Save preset | 502, 6, 20, 20 | |
| Delta | 580, 6, 56, 20 | |
| Full view | 644, 6, 20, 20 | switches to the full view |
| About and settings | 668, 6, 20, 20 | opens the About and settings panel |
| Bypass | 700, 6, 72, 20 | pill key, power icon + "BYPASS" |

Preset window parts:
- **No category caption** in the compact view: there is no room for TRANSPARENT and a name. The
  category is the first line of the window's tooltip.
- Name: x 314, baseline 19.5, 9.5 high. **At most 123.6 wide**: a longer name truncates with an
  ellipsis. "Transparent Ceiling" is 87.5 wide.
- Modified dot: radius 2.4, centred 6 after the name's end, y 16. It keeps at least 6 before the
  divider.
- Divider: x 452, y 10 to 22.
- Menu chevron: centred on x 463.

### GAIN (8, 40, 128, 108)

| Item | Rect / position | Notes |
|---|---|---|
| Gain | centre (72, 80); body diameter 38; ring radius 26, 3 wide | the biggest knob in this view; no panel title (the label names it) |
| "GAIN +6.40 dB" | baseline 118.5: label from x 37.2 (7.5 high), value from x 61.3 (9 high) | value window 59.3, 109.5, 49.5, 12 (laid out for "+20.00 dB") |
| DC Filter | 16, 124, 48, 16 | |
| Gain Match | 68, 124, 60, 16 | |

### Loudness (144, 40, 128, 108)

| Item | Rect / position | Notes |
|---|---|---|
| "INTEGRATED" | x 152, baseline 56 | 7 high caption (a readout caption, as in the full view) |
| Integrated value | right-aligned at x 231, baseline 90; readout 152, 50, 102, 40 | 28 high, light, laid out for "−00.0"; "LUFS" (7.5 high) from x 235 |
| S / M / TP line | baseline 106 | see below this table |
| Auto Reset | 152, 124, 60, 16 | on by default |
| Reset | 216, 124, 48, 16 | |

S / M / TP line: the letters are 7 high, bold; the values are 8 high, each laid out for "−00.0".

| Readout | Letter x | Value from x |
|---|---|---|
| S (short-term) | 152 | 159.6 |
| M (momentary) | 190 | 199.5 |
| TP (true peak max) | 228 | 240.2 |

### LIMITER (280, 40, 184, 208)

| Item | Rect / position | Notes |
|---|---|---|
| "LIMITER" title | x 288, baseline 56 | 7.5 high |
| Character | centre (372, 80); body diameter 26; ring radius 18 | tier 2 |
| "LOUD" / "SMOOTH" | baseline 95; LOUD right-aligned at x 349, SMOOTH from x 395 | 7 high |
| "CHARACTER 2.00" | baseline 118.5: label from x 334.1 (7 high), value from x 385.6 (8.5 high) | value window 383.6, 110.5, 28.3, 11 (laid out for "10.00") |
| Style buttons | 16 high at y 124, 2 apart: OPEN 292 (34 wide), BALANCED 328 (52), TIGHT 382 (34), HARD 418 (34) | row 292, 124, 160, 16, centred on the Character axis x 372; no caption |
| Divider | dashed 4/3, y 152, x 288 to 456 | on the band gutter centre; a section inside the same stage |
| "STEREO" title | x 288, baseline 173 | |
| Transient | centre (328, 195); body diameter 20; ring radius 14 | "TRANSIENT 20 %", baseline 218: label from x 291, value from x 339.3 |
| Sustain | centre (416, 195) | "SUSTAIN 40 %", baseline 218: label from x 384.4, value from x 422 |
| Link | 352, 224, 40, 16 | brackets from x 328 and x 416 (from y 221) down to y 232 and in to the key (x 349 and x 395) |

### MULTIBAND (472, 40, 128, 108)

| Item | Rect / position | Notes |
|---|---|---|
| "MULTIBAND" title | x 480, baseline 56 | 7.5 high, bold: the same title style as LIMITER and STEREO, and as the full view |
| Scale header | baseline 70.5, 7 high | "0" from x 520 and "−12" right-aligned at x 560 (the bar's ends), "dB" right-aligned at x 592 (over the values) |
| Band rows | 480, y, 112, 10 at y 78.5 / 94.5 / 110.5 / 126.5 (16 apart) | baselines 86.5 / 102.5 / 118.5 / 134.5: the HIGH row is on the key-row baseline. See below this table |

Each band row (LOW, LOW MID, HIGH MID, HIGH):
- Name from x 480, 7 high, bold.
- Bar 520, baseline − 6.5, 40, 7 (y 80 / 96 / 112 / 128): 0 to 12 dB, fills from the left.
- Value right-aligned at x 592, 8.5 high, semibold, laid out for "−00.0".

### Bottom band (y 156 to 248)

Shared anatomy:
- Power switch 22 x 12 at (panel x + 8, 164). Title at panel x + 36, baseline 173.
- Knob centre y 195, centred in its panel.
- "LABEL value" line at baseline 218, laid out for the widest value so the label never moves.
- Footer y 224 to 240, text baseline 234.5.

| Module | Rect | Contents |
|---|---|---|
| LIFT | 8, 156, 128, 92 | see below |
| SOFT CLIP | 144, 156, 128, 92 | see below |
| STEREO | in the LIMITER panel, above | |
| PUNCH | 472, 156, 128, 92 | see below |

LIFT:
- Power 16, 164. Title x 44.
- Amount knob centre (72, 195). "AMOUNT" from x 35.1, value from x 73.6. Value window 71.6, 210,
  39.2, 11.
- Footer: "LIFTING" caption, right edge x 58. Bar 66, 230, 26, 5 (0 to 10 dB). Value from x 100
  (laid out for "+10.0").

SOFT CLIP:
- Power 152, 164. Title x 180.
- Mix knob centre (208, 195). "MIX" from x 186, value from x 204.4. Value window 202.4, 210,
  29.6, 11.
- Shape: LOW 155, MID 191, HIGH 227, each 34 x 16 at y 224, centred on x 208. No caption.

PUNCH (drawn off):
- Power 480, 164. Title x 508.
- Amount knob centre (536, 195). "AMOUNT" from x 503.9, value from x 542.4. Value window 540.4,
  210, 29.6, 11.
- Footer: "CATCH" caption, right edge x 518. Bar 526, 230, 28, 5 (0 to 6 dB; the bar stops at 6).
  Value from x 562, laid out for "−00.0" (the number is not clamped).

### METERS (608, 40, 164, 208)

The same arrangement as the full view: **GR | IN · ruler · OUT | Output fader**. Scale labels
are 7 high, baseline = row y + 2.5.

| Item | Rect / position | Notes |
|---|---|---|
| GR meter | 640, 56, 14, 128 | 12 segments (1 dB each), 8.5 high, 2 apart, 2 in; fills from the top; own scale 0 / −6 / −12 right-aligned at x 636 |
| IN meter | bars 674, 56, 4, 128 and 680, 56, 4, 128 | after Gain, on the shared dBFS ruler |
| IN over readout | centred on x 679, baseline 52, 7 high; window 667, 45, 24, 10 (laid out for "+00.0") | "+3.3" here; level with OUT's over lamp |
| Shared ruler | 0 / −10 / −20 centred on x 696 | IN, OUT and the fader |
| OUT meter | bars 708, 56, 4, 128 and 714, 56, 4, 128 | over lamp 708, 49, 10, 4 |
| **Output fader** | track 740.5, 51, 3, 138; cap 22 x 10 centred on x 742; hit rect 731, 51, 22, 138 | cap centre y 56 = 0 dB to y 184 = −20 dB: 128 units, 6.4 per dB. Same gestures and states as the full view |
| Ceiling line | dashed, from x 707 to the cap's left edge (x 731), at the cap centre y | y 56.6 here: the default −0.10 dB, the worst case for the line |
| Labels | baseline 206, 7 high, bold, centred: GR x 647, IN x 679, OUT x 713, OUTPUT x 742 | |
| Values | baseline 218, 8.5 high | GR "−3.4" centred on x 647, semibold, rect 632.9, 210, 28.3, 11. Output "−0.10" centred on x 742, value window 725.1, 210, 33.8, 11 (laid out for "−20.00") |
| True Peak | 662, 224, 68, 16 | on the footer row, centred on the IN/OUT axis x 696 |

### Flow marks

| Mark | Position | Shape |
|---|---|---|
| Gain / DC Filter > Lift | centre (72, 152) | down chevron, 6 wide, 3 high |
| Lift > Soft Clip | centre (140, 170) | right chevron, 3 wide, 6 high |
| Soft Clip > Limiter | centre (276, 170) | right chevron |
| Limiter (Stereo) > Punch | centre (468, 170) | right chevron |
| Punch > Output | centre (604, 170) | right chevron |

Switching views: the view key in each header. The window changes base size. Compact keeps the
current scale but never below 100 %; switching back to full restores the full view's own last
scale (section 1, item 11).

## 5. Every control and where it is

| Control | Parameter ID | Range, default | Full view | Compact view |
|---|---|---|---|---|
| Gain | `gain` | 0 to 20 dB, 0.00 | hero knob, tower, centre (712, 180) | knob, GAIN panel, (72, 80) |
| Output | `output` | −20 to 0 dB, −0.10 | **vertical fader** right of OUT, track centre x 1052 | vertical fader right of OUT, x 742 |
| Gain Match | `link` | off/on, off | key 720, 308 | key 68, 124 |
| DC Filter | `dc` | off/on, off | key 600, 308 | key 16, 124 |
| True Peak | `truepeak` | off/on, off | key 944, 490, under the meters | key 662, 224 |
| Character | `character` | 0 to 10, 2.00 | knob, LIMITER, (712, 418) | knob, LIMITER, (372, 80) |
| Style | `style` | Open, Balanced, Tight, Hard; Balanced | 4 buttons under Character, y 490 | 4 buttons under Character, y 124 |
| Lift on, Lift Amount | `liftOn`, `lift` | off; 0 to 10 dB, 0.0 | power 32, 560 + knob (144, 610) | power 16, 164 + knob (72, 195) |
| Soft Clip on, Mix, Shape | `clipOn`, `clipMix`, `clipShape` | off; 0 to 100 %, 0; Low, Mid, High; Mid | power 304, 560 + knob (416, 610) + 3 buttons y 666 | power 152, 164 + knob (208, 195) + 3 buttons y 224 |
| Punch on, Punch Amount | `punchOn`, `punch` | off; 0 to 200 %, 0 | power 896, 560 + knob (992, 610) | power 480, 164 + knob (536, 195) |
| Stereo Transient, Sustain | `stereoTransient`, `stereoSustain` | 0 to 100 %, 0 each | knobs (664, 610), (760, 610) | knobs (328, 195), (416, 195) |
| Stereo Link | `stereoLink` | off/on, on | key 684, 666 | key 352, 224 |
| Delta | `delta` | off/on, off | header key 896, 8 | header key 580, 6 |
| Bypass | `bypass` | off/on, off | header key 1036, 8 | header key 700, 6 |
| Presets | (not a parameter) | factory + user | header, x 404 to 744 | header, x 282 to 522 |
| View switch, About | (UI) | | header 976, 8 and 1004, 8 | header 644, 6 and 668, 6 |
| Loudness Auto Reset, Reset | (not parameters) | auto reset on | 448, 72 and 448, 96 | 152, 124 and 216, 124 |
| Peak Labels | (UI state) | on | key 128, 128 | not shown (no graph) |
| MULTIBAND expand / restore | (UI state) | not expanded | 508, 332 / 508, 156 | not shown (no graph) |
| Window size | (UI) | | corner resizer 1104, 704, 16, 16 | corner resizer 772, 248, 8, 8 |

Readouts (no parameter):
- Integrated, Short-term, Momentary, True Peak Max: both views.
- History and Recovery: full view only.
- Per-band reduction: full view in the cells, lids and spectrum; compact view in four rows with
  bars and values.
- GR, IN (with its over readout), OUT: both views.
- LIFTING and CATCH: both views, in the module footers.

**Meter clicks.** A click on IN clears its peak holds and its over readout. A click on GR clears
it. A click on OUT clears its holds and its over lamp. OUT has the over lamp: full 1005, 94, 15,
5; compact 708, 49, 10, 4. IN has the over readout in the same row: full 958.1, 91, 26.9, 11;
compact 667, 45, 24, 10.

**Value windows.** Double-click a value to type one. Each window is the value's reserved width
plus 2 on each side, from 2 above the cap height to 3 below the baseline. The GR value and the
IN over readout are readouts only.

| Value | Widest value | Full view rect | Compact view rect |
|---|---|---|---|
| Gain | +20.00 dB | 667.1, 281, 89.8, 18 | 59.3, 109.5, 49.5, 12 |
| Character | 10.00 | 694.3, 466, 35.5, 13 | 383.6, 110.5, 28.3, 11 |
| Output | −20.00 dB (compact −20.00) | 1022.2, 466, 59.5, 13 | 725.1, 210, 33.8, 11 |
| Lift Amount | +10.0 dB | 120, 648, 48, 13 | 71.6, 210, 39.2, 11 |
| Mix | 100 % | 398, 648, 36, 13 | 202.4, 210, 29.6, 11 |
| Transient | 100 % | 646, 648, 36, 13 | 337.3, 210, 29.6, 11 |
| Sustain | 100 % | 742, 648, 36, 13 | 420, 210, 29.6, 11 |
| Punch Amount | 200 % | 974, 648, 36, 13 | 540.4, 210, 29.6, 11 |
| GR (readout) | −00.0 | 910.9, 465, 38.3, 14 | 632.9, 210, 28.3, 11 |
| IN over (readout) | +00.0 | 958.1, 91, 26.9, 11 | 667, 45, 24, 10 |

Other widest values:
- Loudness numbers and band values: "−00.0".
- LIFTING: "+10.0 dB" (compact "+10.0").
- CATCH: "−00.0 dB" (compact "−00.0"). The bar stops at 6 dB; the number is not clamped.
- Preset category: "TRANSPARENT" (full view only). Preset name: truncated with an ellipsis at 120
  wide (compact 123.6), before the modified dot.

## 6. Art the skin designer delivers

Sizes at 1x; deliver PNG at 2x (and SVG where it is vector), each on a transparent background.
**States:** every interactive asset comes in the full set from section 1, item 3: normal, hover,
pressed or dragging, on and off where it toggles, and disabled. The Parts column lists them per
asset so nothing is missed.

Main window:

| Asset | 1x size | Parts and states |
|---|---|---|
| Gain knob (tier 1) | 192 x 192 (ticks to radius 96; ring radius 84, 4 wide; body diameter 120) | static body with shadow; separate pointer or rotating cap layer; value ring track; tick marks. Scale numbers are text. Normal, hover, dragging, disabled |
| Character knob (tier 2) | 84 x 84 (ring radius 40, 3 wide; body diameter 60) | body, pointer layer, ring track. Normal, hover, dragging, disabled |
| Module knob (tier 3) | 56 x 56 (ring radius 26, 3 wide; body diameter 38) | same parts and states. **Also the compact Gain knob** (same size, same art) |
| Compact knobs | 40 x 40 (Character: ring radius 18, 2.5 wide, body diameter 26); 32 x 32 (modules: ring radius 14, 2.5 wide, body diameter 20) | same parts and states |
| Output fader | track 4 x 352 and 3 x 138; cap 36 x 16 and 22 x 10 | track (9-slice); cap normal, hover, dragging, following Gain, disabled |
| Power switch | 26 x 14 and 22 x 12 | off, on, hover, pressed, disabled |
| Key | any width; 24, 20 and 16 high | 9-slice: normal, hover, pressed, on, disabled; optional lamp (full view only): off, lit, disabled |
| Pill key (Bypass) | 68 x 24 and 72 x 20 | normal, hover, pressed, on, disabled; power icon |
| Icon key | 24 x 24, 20 x 20 | normal, hover, pressed, disabled |
| Selector button | full: 42 x 20 and 60 x 20 (Style and Shape, one height); compact: 34 x 16 and 52 x 16 | normal, hover, pressed, selected, disabled |
| Preset window | 256 x 24 and 168 x 20 | 9-slice well: normal, hover, pressed (menu open); modified dot; the divider and chevron are drawn in code or as icons |
| GR meter | 28 x 336 (24 segments, 11.92 high) and 14 x 128 (12 segments, 8.5 high) | track; segment off and lit |
| IN / OUT bar | 6 x 336, 4 x 128 | empty track; fill and peak hold are drawn in code |
| Over lamp (OUT) | 15 x 5, 10 x 4 | off, lit |
| Activity bar | 64 x 6, 56 x 6, 26 x 5, 28 x 5 | track; fill drawn in code |
| Recovery segment | 10 x 6 (five in a row, 1.5 apart) | off, lit, disabled |
| Band cell | 9-slice, 30 and 36 high | normal (name and value are text) |
| Compact band bar | 40 x 7 | track; fill drawn in code |
| Resize grip | 16 x 16 and 8 x 8 | normal, hover, dragging (JUCE's corner resizer, `LookAndFeel::drawCornerResizer`) |
| Panels | display, tower, meters, module, compact panels | 9-slice backgrounds; History and MULTIBAND wells (recessed screens) |
| Window background | 1120 x 720 and 780 x 256 | |
| Icons | 12 to 16 | previous, next, save, menu chevron, compact, full, about, reset, power, expand, restore, flow chevron, check mark |
| Graph colours | | see below this table |

Pop-ups. These are in the skin scope too: style them with this skin, not with the v2 palette
tokens that UI-SPEC 10, 13 and 14 name (`tooltipBg`, `jade` and the rest are reference only).
Their behaviour and placement stay as in those sections; this file does not draw them.

| Asset | 1x size | Parts and states |
|---|---|---|
| Tooltip panel | 9-slice; text width up to 240 plus 12 padding each side | panel and edge; caret 6 units, in four directions (top, bottom, left, right); title and body text styles; the thin rule above a knob's gesture line (UI-SPEC 13) |
| Preset menu panel | 9-slice; as wide as the preset window, at least 240 | panel and shadow; category header row (caption style); preset row: normal, hover, current (with the check mark), disabled (Rename and Delete on factory presets); "modified" tag; separator line |
| Dialog dim layer | the whole window | one translucent layer over the editor behind any card |
| Licence card; About and settings card | licence 380 x 300; About and settings 440 x 364 (344 without the SETTINGS row), compact view 616 x 232 | card; logo tile 26 x 26; text-field well, 32 high, with normal, focused and error states; status lamp: error and success; the **Check for updates** switch: on, off, hover, keyboard focus |
| Preset dialog card | 320 wide, height by content | the same card style for Save As, Rename and Delete; the same text-field well |
| Dialog keys | as keys, 24 high | secondary key (Cancel, Buy a licence, Deactivate, Close) and **one primary key** (Activate, Save, Replace, Delete): each normal, hover, pressed, disabled |

Graph colours:
- History: input fill, output fill, output line, reduction line, grid, labels, ceiling.
- Multiband: the "taken away" fill (one for every band, the same as its legend swatch), input
  dash, output line and fill, lid fill and edge, frequency grid (expanded only).
- Peak labels: filled and outlined.

Drawn in code from the designer's colours, so they stay live and sharp:
- value ring arcs, meter fills and peak holds, and both graphs;
- the flow wire and chevrons, the limiter bracket, the Link brackets, rules and dividers (solid and
  dashed, section 1 item 12);
- the legend swatches;
- all numbers.

## 7. What changed from v3 (the owner's round-3 points)

1. **"Output should be a slider next to the output level."**
   - Output is now a vertical fader directly right of the OUT meter, in both views.
   - IN, OUT and the fader share one 0 to −20 dBFS ruler, drawn once between IN and OUT, so the
     cap sits level with the OUT reading it sets and 0 dBFS is the same row on IN and OUT. A dashed
     line runs from the cap across the OUT bars at the ceiling.
   - The value is under the fader ("−1.00 dB").
   - Travel: 336 units in the full view (16.8 per dB), 128 in the compact view (6.4 per dB). Shift
     drags fine. While Gain Match is on, the cap shows that it is following Gain.
   - There is no Output knob anywhere.
2. **"Limiter style should not split up the bottom knobs... it should be relocated."**
   - Style left the bottom row. Its four buttons (OPEN, BALANCED, TIGHT, HARD: full words, one
     tooltip each) now sit directly under Character in the LIMITER section of the tower.
   - The buttons are centred on the Character axis (x 712), and the STYLE caption hangs to their
     left. The compact view does the same, centred on x 372, without the caption.
   - The bottom row is now Lift > Soft Clip > Stereo > Punch, with every knob on one line (y 610)
     and every footer on one row (666 to 686). Lift and Soft Clip are two equal cards.
   - Style and Soft Clip Shape are the same selector everywhere: separate buttons, 20 high, under
     their knob.
3. **"Where did the multi band thing go?"** It is back and always on screen, under History in the
   display panel:
   - LOW / LOW MID / HIGH MID / HIGH cells, each with the band name over its live reduction.
   - Reduction lids on the spectrum's own dB scale.
   - The input and output spectrum, with what was taken away in one fill.
   - The crossovers labelled (121 Hz, 1.4 kHz, 6.8 kHz).
   - The plot shares the History plot's x (64 to 520) and its left dB-label gutter, so the two
     graphs stack cleanly.
   - The expand key gives it the whole graph area.
   - The compact view has its own MULTIBAND panel: four named band rows with bars and values.
   - The v3 History/Spectrum tabs and the thin unlabelled band bars are gone.
4. **"Do better on the layout."**
   - An 8-unit grid with 16-unit margins, gutters and padding.
   - Three columns and two bands whose edges line up, and named shared rows (section 2), so
     labels, values, keys and knobs line up across panels.
   - Three knob tiers and one module anatomy. Selectors never sit inside knob rows.
   - The signal path is drawn in the gutters: a dashed wire with direction chevrons, and a bracket
     that shows Character, Style and Stereo are one limiter stage.
   - The meters: GR on its own scale, then IN and OUT on one dBFS ruler, then the fader. Every
     scale uses the same five rows.
   - The compact module row follows the signal too; the three small compact columns are equal
     (128) and the band rows sit on the key-row pitch.
   - Every value is laid out for its widest value, the preset category and name included.
   - An automatic layout check: overlaps, containment, flow marks, label padding, minimum gaps on
     a line, the ceiling line's whole travel, and minimum text size. It reports 0 issues. Every
     rect is also in JSON.
5. Other moves:
   - Gain moved to the top of the tower, with DC Filter (the next stage) to the left of the axis
     and Gain Match to the right.
   - The meters have their own panel. IN shows the level after Gain on the shared dBFS ruler, with
     an over readout for what goes above 0 dBFS. GR has its own labelled 0 to −12 dB scale. OUT
     has an over lamp.
   - True Peak is a key alone under the meters.
   - Peak Labels and a read-only Recovery indicator sit in the History title row.
   - Punch has a CATCH meter in its footer (`MeterFrame::catchReductionDb`).
   - Base sizes changed from v3's 1000 x 680 (full) and 720 x 236 (compact) to 1120 x 720 and
     780 x 256. The full-view header went from 52 to 40 high.
   - Both views place the corner resizer, in the window margin.
