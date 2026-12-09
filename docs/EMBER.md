# Ember: the AnyMeans Audio plug-in look

Ember is the look shared by the AnyMeans Audio plug-ins. LufsMaxx is the first plug-in built with it.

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
| `plugin/src/ui/Style.h/.cpp` | The colours and fonts dialogs use (licence screens, About and settings), mapped onto Ember. Also tells Ember where the font files are. |
| `plugin/src/ui/Controls.h/.cpp` | Controls attached to parameters: knobs, the fader, keys, selectors, the preset display, menus, tooltips. |
| `plugin/src/ui/Meters.h/.cpp` | The screens: `MainScreen` (full view: loudness, history, multiband), `LoudnessScreen` and `BandMeters` (compact view), and `MeterStrip` (GR, in, out), which has a full and a compact layout. |
| `plugin/src/PluginEditor.cpp` | The layout of both views: full 1120 × 720 and compact 780 × 256 base units, each scaled as a whole from 75 % to 200 %. The view key in the header switches; the view is saved with the session. While an overlay (the licence screen) is up, the full view is shown. |

To use Ember in another plug-in: copy `Ember.h`, `Ember.cpp` and the six font files, then define
`ember::fontSources()` (see `Style.cpp`).

## What is built, what is not

Built: the full view, the compact view, tooltips, the preset menu, the save / rename / delete
dialogs, About and settings, the licence screens, the update notice.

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
  dropped unanswered; it closes the About and settings panel, the preset menu and a value being
  typed.
- The Output fader's cap follows the pointer: a drag over the fader's length sweeps its range,
  in both views.
- The keys with a lamp (Delta, DC Filter, Gain Match, True Peak) have it in both views. In the
  compact view's narrower keys the lamp sits 3.5 units from the name instead of 7, and key names
  are set a little tighter (tracking 0.08). Stereo Link is a plain key in both views.
- The full view's Peak Labels key is not saved; it keeps its setting across view switches while
  the editor is open.
- A notice that a newer version is out sits in the header of both views where the company name
  is printed, and the company name is left out while it shows. It covers no control and is
  hidden while an overlay is up. See "Update notice" below.

## Update notice

The notice is one line in the header: a lit lamp, the text, Download, and a flat × (no key
body). All values are editor units.

| | Full view | Compact view |
| --- | --- | --- |
| Bar bounds | 140, 0, 248 × 40 (right edge 388) | 98, 0, 176 × 32 (right edge 274) |
| Lamp centre | 12, 20 | 10, 16 |
| Text x, y, height | 21, 8, 24 (9 right of the lamp's centre) | 18, 6, 20 (8 right of the lamp's centre) |
| Word font | Space Grotesk medium 9 pt | Space Grotesk medium 8.25 pt |
| Version font | DM Mono 8.5 pt | DM Mono 8 pt |
| Download | text key "DOWNLOAD" (8.5 pt), 66 × 24 | icon key (a long down arrow), 20 × 20 |
| × box | 20 × 24, glyph 18 | 14 × 20, glyph 14 |
| Gaps: text to Download, Download to ×, text to × (no Download) | 8, 4, 6 | 5, 2, 5 |
| Most text width: with Download, without | 129, 201 | 117, 139 |

- Packing: the keys follow the text. The text box is exactly as wide as the text on show, then
  the gap, then Download, then ×. With the widest text, the × ends at the bar's right edge; its
  ink is about 22 (compact: 12) from the "<" preset key. Clicks right of the × go through to the
  header.
- The text starts far enough right of the lamp that the lamp's glow never touches the first
  letter, in both views and at 75 %.
- Download shows only when the store gives a download link for this computer's system. Linux,
  a development platform only, follows the Mac link. Without a link there is no Download key;
  the × follows the text.
- The text is the store's message when it sends one, in both views. A message that does not fit
  is cut at the end of a word and "…" is added; the line never ends on a one-letter word such as
  "a". If not even the first word fits, the built sentence is shown instead.
- Without a message the text is "LufsMaxx 0.10.2 is available". This sentence is never cut: if it
  is too wide, it is squeezed sideways, to no less than 0.85 of its width (the height stays). A
  version of 10 characters or fewer always fits so. A longer one (no real LufsMaxx version is)
  still gives a notice: the line drops "LufsMaxx" ("10.10.10.10 is available"), and a version too
  long even for that is cut at its end, never after a dot, with "…" ("999999999.99… is
  available").
- All notice text is 8 pt or more. The hover help holds the whole text: the built sentence, or
  the store's message up to 300 characters (a longer one is cut there, with "…"). × hides the
  notice for that exact version only (the owner's rule). The dismissed versions are kept as a
  list, so a store that rolls back to a version the user dismissed never brings it back; any
  other version newer than the plug-in, older or newer than a dismissed one, shows a notice.
- Download is printed in the lamp's light (lit), not in the grey of the header's keys, so in the
  compact view its arrow is never taken for the Save preset key's arrow into a tray. It turns
  white-hot under the mouse.
- A click never moves the keyboard focus to a key the user did not click: not a click on the
  background, a knob or the notice's text, not a click on Download or × (neither takes the focus),
  and not the notice going after a dismissal. Closing About and settings or a preset dialog with
  the mouse (Close, Cancel, OK, or a click outside the card) leaves no key with the focus; closing
  it from the keyboard (Escape, or Return on a key) gives the focus back to the gear key or the
  preset display. So a later Return (go to start in many hosts) never opens the download,
  dismisses a version, loads another preset or reopens a panel. Once a key has the focus, Tab
  reaches every key, the notice's two first; with no key focused, Tab goes to the host.
- A key or the preset display that has the focus from the keyboard (Tab, or a dialog closed
  from the keyboard) shows a 1-unit ember ring just outside its outline, as Close does. A soft
  key on a screen (Auto Reset, Reset, Peak Labels) shows it one unit inside its outline, and a
  selector's segment (Style, Shape) on its own edge. A click that gives a key the focus shows no
  ring, and Return is then not the key's: it goes to the host, so a key clicked earlier is never
  pressed again by a Return meant for the host. Tab moves on from it, with the ring. A key that
  showed the ring when the window lost the focus shows it again when the window gets it back,
  and after a view switch from the keyboard the new view key shows it.
- Tab walks the header left to right: the notice's keys, "<", the preset display, ">", Save,
  Delta, the view key, the gear and Bypass; then the rest of the editor, top to bottom.

### Update notice: for the store

- With Download there is room for about 25 characters in both views. Without it, about 40 in the
  full view and 30 in the compact view. Starting with "LufsMaxx " uses 9 of those 25.
- A longer message is cut at the end of a word, with "…". Put the news first and keep it short,
  for example "0.10.2 adds a fifth mode" (24 characters).
- The hover help shows up to 300 characters of the message.
- The version number is printed in DM Mono when it stands whole in the message.

## About and settings

The gear key in the header (named and hover help "About and settings") opens **About and
settings**. The card's top margin holds its name, **ABOUT AND SETTINGS**, in the size and tone
of the SETTINGS and LICENCE captions, above the logo, so users who look for Settings find it. When the plug-in has the update check, the panel has
a one-line **SETTINGS** row with the switch **Check for updates** (on by default). Without the
update check (development builds only) the row is not there, the heading reads **ABOUT**, and the
gear key is named "About" (hover help "Product, version and licence.").

The gear is the one filled icon (the others are strokes): six broad teeth round a large hole, so
it still reads as a gear at the compact view's 11-pixel icon size and at 75 % zoom. On the
24-unit icon grid: outer radius 10.5 (teeth 4.8 wide at the tip), body radius 7.6, hole radius
4.2.

| | Full view (tall card) | Compact view (wide card) |
| --- | --- | --- |
| Card | 440 × 364 with the row (344 without), centred | 616 × 232, centred |
| Margins (the inner area) | top 32 (it holds the heading), sides and bottom 24 | same |
| Heading "ABOUT AND SETTINGS" | card x 24, y 10, 14 high, 10 pt caption (as SETTINGS and LICENCE), dim | same |
| SETTINGS row (in the inner area) | 0, 144, 392 × 26 | 176, 0, 312 × 26, left of Close |
| Caption | "SETTINGS" at the row's left, 10 pt, dim (as "LICENCE") | same |
| Switch component | row x 72, 158 × 26 | same |
| Licence section | inner 0, 184, 392 × 96 (164 without the row) | inner 176, 34, 392 × 96 |

- The switch component is the label, then the track. The label starts 4 units in, so the focus
  ring (shown for keyboard focus only, not after a click) clears its first letter. The track is
  26 × 14 and sits 9 after the label. The component reaches 6 past the track, so the ON glow
  stays inside. Its accessible role is a toggle button.
- When the panel opens, the keyboard focus is on Close, and Tab moves only among the panel's
  keys (Close, the switch, Deactivate): never to the header behind the dimmed editor. The key
  with the focus shows a 1-unit ember ring (Close and Deactivate round the key, the switch round
  its name and track). Close shows it as the panel opens, so a keyboard user sees where Return
  goes. After that only Tab moves the focus: a click on a key does not take it. With the focus
  on the switch, Space or Return flips it, once per press (holding the key flips it once).
- The panel reads the switch from the user settings file as it opens, also in the first seconds
  after the window opened (before the first check), so it never shows a stale state.
- Off means no request is sent at all, and the notice goes from every open LufsMaxx window in the
  same DAW at once. Other DAWs follow when one of their LufsMaxx windows or About and settings
  panels opens. The choice is kept in the user settings file
  (`<app data>/Anymeans/LufsMaxx/Settings.xml`, key `updateCheck`).
- No check is made while an overlay (the licence key screen) is up, so nothing is sent before
  the user can reach the switch.
- On Linux (a development platform only) closing the plug-in can wait up to about a second for a
  running check, and a hung DNS lookup can hold the message thread while the check is cancelled.
  macOS and Windows do not have this.

## Naming

The limiter's speed knob is labelled **Response** (Fast … Slow). Its parameter ID is still
`character`, so saved sessions and presets load unchanged.

## Try it

```
cmake -B build -G Ninja -DLUFSMAXX_ACTIVATION=OFF -DLUFSMAXX_UPDATE_CHECK=OFF
cmake --build build --target LufsMaxx_Standalone
LUFSMAXX_NO_UPDATE_CHECK=1 build/plugin/LufsMaxx_artefacts/Release/Standalone/LufsMaxx --demo --demo-preset=5
```

`--demo` feeds test audio so the meters move. `--demo-preset=N` starts on factory preset N.
`--demo-view=compact` opens in the compact view.

A build with the update check asks the real store about 3 s after its window opens. Build with
`-DLUFSMAXX_UPDATE_CHECK=OFF`, or set `LUFSMAXX_NO_UPDATE_CHECK=1` when you run it (the notice then
never shows). To see the notice, build with `-DLUFSMAXX_STORE_URL=http://127.0.0.1:8765` and serve
`/api/version` from a local test server. Never ship that build.
