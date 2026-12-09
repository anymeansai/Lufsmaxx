#!/usr/bin/env python3
"""Draws the LufsMaxx layout v4 wireframes (grey boxes, no skin) and writes the exact rects.

Run:  python3 docs/layout/make_layout.py

Writes next to this file:
  layout-full.svg / .png       full view, 1120 x 720 base units
  layout-spectrum.svg / .png   display panel with MULTIBAND expanded
  layout-compact.svg / .png    compact view, 780 x 256 base units
  rects-full.json, rects-spectrum.json, rects-compact.json   one rect per control and readout
PNGs are rendered at 2x with rsvg-convert (when installed).

It also prints a layout check: text/control overlaps, items leaving their panel, flow marks
touching a panel, key and selector labels closer than the minimum padding to their key edge
(8 full view, 6 compact), items on one line closer than their minimum gap (preset caption >
name > modified dot > divider, loudness unit > next value, IN/OUT bars > shared ruler, OUT >
fader cap, frequency-axis labels), lines that sweep across text over their whole travel (the
ceiling line), and text below the minimum size (8 full view, 7 compact). Text is measured with the
real Inter fonts through PIL when they are installed. Any text holding a digit is measured
and drawn with tabular figures (Inter 'tnum'), and live values reserve the width of their
widest value, so the check covers the worst case.

Every number here is the same as in docs/UI-LAYOUT.md. Change both together.

Layout idea (full view): three columns that follow the signal.
  C1  DISPLAY (loudness, history, multiband)          over   LIFT | SOFT CLIP (two equal cards)
  C2  TOWER: GAIN hero (+ DC Filter, Gain Match) > LIMITER (Character, Style) + STEREO, one stage
  C3  METERS (GR | IN . shared dBFS ruler . OUT | OUTPUT fader) (+ True Peak)   over   PUNCH
The bottom band (Lift, Soft Clip, Stereo, Punch) is one row in signal order on a shared knob line.
"""

import functools
import itertools
import json
import math
import os
import random
import shutil
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))

# ---------------------------------------------------------------------------------------------
# Wireframe greys (not design: the skin designer sets the look)

PAGE = "#ffffff"
BG = "#ececec"
PANEL = "#dcdcdc"
WELL = "#c4c4c4"
EDGE = "#8a8a8a"
CTRL = "#f7f7f7"
DARK = "#555555"
INK = "#222222"
DIM = "#6b6b6b"
RULE = "#b4b4b4"
GRID = "#4a4a4a"   # graph grid, drawn as a low-contrast overlay above the level fills
NOTE = "#1f5fbf"   # annotation colour (notes only, not design)
FONT = "Inter, DejaVu Sans, sans-serif"
DIM_OP = 0.45      # opacity of anything drawn disabled or switched off

# ---------------------------------------------------------------------------------------------
# Text measurement (real Inter metrics when available, rough estimate otherwise)

FONT_DIR = "/usr/share/fonts/opentype/inter/"
FONT_FILES = {300: "Inter-Light.otf", 400: "Inter-Regular.otf", 500: "Inter-Medium.otf",
              600: "Inter-SemiBold.otf", 700: "Inter-Bold.otf"}
try:
    from PIL import ImageFont, features
    _HAVE_PIL = all(os.path.exists(os.path.join(FONT_DIR, f)) for f in FONT_FILES.values())
    _HAVE_TNUM = _HAVE_PIL and features.check("raqm")
except ImportError:      # pragma: no cover
    _HAVE_PIL = _HAVE_TNUM = False
_fonts = {}


def _font(weight, size):
    k = (weight, round(size * 10))
    if k not in _fonts:
        _fonts[k] = ImageFont.truetype(os.path.join(FONT_DIR, FONT_FILES[weight]), size * 10)
    return _fonts[k]


def _tab(s):
    """Text with a digit is set in tabular figures."""
    return _HAVE_TNUM and any(c.isdigit() for c in s)


@functools.lru_cache(maxsize=None)
def _glyph_adv(c, weight, size, tnum):
    f = _font(weight, size)
    return (f.getlength(c, features=["tnum"]) if tnum else f.getlength(c)) / 10


def text_box(s, size, weight=400, spacing=0):
    """Advance width, ink top and ink bottom (relative to the baseline) of a text."""
    if _HAVE_PIL:
        f = _font(weight, size)
        if _tab(s):
            adv = sum(_glyph_adv(c, weight, size, True) for c in s) + spacing * len(s)
        else:
            adv = f.getlength(s) / 10 + spacing * len(s)
        _, t, _, b = f.getbbox(s, anchor="ls")
        return adv, t / 10, b / 10
    adv = sum((0.3 if c in "il.,:;'|!1 " else 0.62) * size + spacing for c in s)
    return adv * (1.04 if weight >= 600 else 1), -0.73 * size, 0.05 * size


def tw(s, size, weight=400, spacing=0):
    """Visual width of a text (no trailing letter spacing)."""
    return text_box(s, size, weight, spacing)[0] - (spacing if spacing else 0)


def span(x, s, size, weight=400, spacing=0, anchor="start", reserve=None):
    """Left and right x of a text as laid out (the wider of the text and its reserve)."""
    out = []
    for t in (s, reserve) if reserve else (s,):
        adv = text_box(t, size, weight, spacing)[0]
        x0 = x if anchor == "start" else x - adv / 2 if anchor == "middle" else x - adv
        out.append((x0, x0 + adv - (spacing if spacing else 0)))
    return min(a for a, _ in out), max(b for _, b in out)


def _esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;")


# ---------------------------------------------------------------------------------------------
# SVG canvas with a registry of exact rects (JSON) and a layout checker


class Svg:
    def __init__(self, w, h, page_w=None, page_h=None, origin=(0, 0), min_text=8, min_pad=8, gutter_tol=2):
        self.w, self.h = w, h                    # window size (base units)
        self.ox, self.oy = origin                # top-left of the drawing in window units
        self.pw, self.ph = page_w or w, page_h or h
        self.parts = []
        self.items = {}                          # name -> spec entry (JSON)
        self.boxes = []                          # collision boxes
        self.panels = {}                         # name -> (x, y, w, h)
        self.cur = None                          # current panel (containment context)
        self.min_text = min_text
        self.min_pad = min_pad                   # key / selector label padding to the key edge
        self.gutter_tol = gutter_tol             # flow marks keep this far from every panel
        self.small = []
        self.pad_issues = []
        self.sweeps = []                         # regions a moving line covers over its travel

    # --- registry ---
    def spec(self, name, x, y, w, h, **extra):
        d = {"rect": [round(x, 1), round(y, 1), round(w, 1), round(h, 1)]}
        for k, v in extra.items():
            if isinstance(v, float):
                v = round(v, 1)
            elif isinstance(v, (list, tuple)) and v and all(isinstance(t, (int, float)) for t in v):
                v = [round(t, 1) for t in v]
            d[k] = v
        self.items[name] = d

    def box(self, kind, owner, x0, y0, x1, y1, shape=None, label="", panel="__cur__"):
        self.boxes.append({"kind": kind, "owner": owner, "r": (min(x0, x1), min(y0, y1), max(x0, x1), max(y0, y1)),
                           "shape": shape, "label": label or owner,
                           "panel": self.cur if panel == "__cur__" else panel})

    def fit(self, name, tx0, tx1, left, right):
        """Label [tx0, tx1] must keep min_pad from [left, right] (key edges, or the lamp on the left)."""
        pl, pr = tx0 - left, right - tx1
        if pl < self.min_pad - 0.05 or pr < self.min_pad - 0.05:
            self.pad_issues.append(f"  label padding {name}: left {pl:.1f}, right {pr:.1f} (min {self.min_pad})")

    def gap(self, name, a_end, b_start, minimum):
        """Two items on one line: b must start at least `minimum` after a ends."""
        if b_start - a_end < minimum - 0.05:
            self.pad_issues.append(f"  gap {name}: {b_start - a_end:.1f} (min {minimum})")

    def sweep(self, name, x0, y0, x1, y1):
        self.sweeps.append((name, x0, y0, x1, y1))

    # --- drawing ---
    def add(self, s):
        self.parts.append(s)

    def rect(self, x, y, w, h, fill=CTRL, stroke=EDGE, r=4, sw=1, dash=None, opacity=1):
        d = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<rect x="{x:.2f}" y="{y:.2f}" width="{w:.2f}" height="{h:.2f}" rx="{r}" fill="{fill}" '
                 f'stroke="{stroke}" stroke-width="{sw}" opacity="{opacity}"{d}/>')

    def line(self, x1, y1, x2, y2, stroke=EDGE, sw=1, dash=None, opacity=1):
        d = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<line x1="{x1:.2f}" y1="{y1:.2f}" x2="{x2:.2f}" y2="{y2:.2f}" stroke="{stroke}" '
                 f'stroke-width="{sw}" opacity="{opacity}"{d}/>')

    def circle(self, cx, cy, r, fill=CTRL, stroke=EDGE, sw=1, opacity=1):
        self.add(f'<circle cx="{cx:.2f}" cy="{cy:.2f}" r="{r}" fill="{fill}" stroke="{stroke}" '
                 f'stroke-width="{sw}" opacity="{opacity}"/>')

    def path(self, d, fill="none", stroke=EDGE, sw=1, opacity=1, dash=None):
        da = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<path d="{d}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}" opacity="{opacity}" '
                 f'stroke-linejoin="round" stroke-linecap="round"{da}/>')

    def text(self, x, y, s, size=10, fill=INK, anchor="start", weight=400, spacing=0, owner=None,
             check=True, opacity=1, reserve=None):
        """Draw a text. Text with digits is set glyph by glyph on tabular advances (the SVG
        renderer ignores 'tnum'). reserve = widest value it can show: the check box covers it."""
        adv, t, b = text_box(s, size, weight, spacing)
        vis = adv - (spacing if spacing else 0)
        x0 = x if anchor == "start" else x - adv / 2 if anchor == "middle" else x - adv
        op = f' opacity="{opacity}"' if opacity != 1 else ""
        if fill != NOTE and _tab(s):
            parts, cx = [], x0
            for c in s:
                at = _glyph_adv(c, weight, size, True)
                ap = _glyph_adv(c, weight, size, False)
                if c != " ":
                    parts.append(f'<text x="{cx + (at - ap) / 2:.2f}" y="{y:.2f}">{_esc(c)}</text>')
                cx += at + spacing
            self.add(f'<g font-family="{FONT}" font-size="{size}" fill="{fill}" font-weight="{weight}"{op}>'
                     + "".join(parts) + "</g>")
        else:
            ls = f' letter-spacing="{spacing}"' if spacing else ""
            self.add(f'<text x="{x:.2f}" y="{y:.2f}" font-family="{FONT}" font-size="{size}" fill="{fill}" '
                     f'text-anchor="{anchor}" font-weight="{weight}"{ls}{op}>{_esc(s)}</text>')
        if check and fill != NOTE:
            bx0, bx1 = span(x, s, size, weight, spacing, anchor, reserve)
            self.box("text", owner or f"t{len(self.boxes)}", bx0, y + t, bx1, y + b, label=s)
            if size < self.min_text:
                self.small.append((s, size))
        return vis

    def save(self, name):
        body = "\n".join(self.parts)
        svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{self.pw}" height="{self.ph}" '
               f'viewBox="{self.ox} {self.oy} {self.pw} {self.ph}">\n'
               f'<rect x="{self.ox}" y="{self.oy}" width="{self.pw}" height="{self.ph}" fill="{PAGE}"/>\n'
               f'{body}\n</svg>\n')
        path = os.path.join(HERE, name + ".svg")
        with open(path, "w") as f:
            f.write(svg)
        if shutil.which("rsvg-convert"):
            subprocess.run(["rsvg-convert", "-z", "2", "-o", os.path.join(HERE, name + ".png"), path], check=True)

    def save_rects(self, name, meta):
        panels = {k: {"rect": list(v)} for k, v in self.panels.items()}
        with open(os.path.join(HERE, name + ".json"), "w") as f:
            json.dump({"meta": meta, "panels": panels, "items": self.items}, f, indent=1)

    # --- checker ---
    def report(self, name):
        issues = []

        def inside(shape, px, py):
            kind = shape[0]
            if kind == "knob":
                _, cx, cy, body, ring, sw, extra = shape
                dx, dy = px - cx, py - cy
                d = math.hypot(dx, dy)
                if d <= body + 0.6:
                    return True
                ang = math.degrees(math.atan2(dx, -dy))      # 0 = up, clockwise positive
                if abs(ang) <= 135.5:
                    if ring - sw / 2 - 0.6 <= d <= ring + sw / 2 + 0.6:
                        return True
                    if extra and extra[0] - 0.6 <= d <= extra[1] + 0.6:
                        return True
                return False
            return False

        def hit(a, b):
            ax0, ay0, ax1, ay1 = a["r"]
            bx0, by0, bx1, by1 = b["r"]
            pad = 0.5 if "text" in (a["kind"], b["kind"]) else 0.0
            ix = min(ax1, bx1) - max(ax0, bx0)
            iy = min(ay1, by1) - max(ay0, by0)
            if ix <= -pad or iy <= -pad:
                return None
            if a["kind"] != "text" and b["kind"] != "text" and (ix <= 0.5 or iy <= 0.5):
                return None
            for p, q in ((a, b), (b, a)):
                if p["shape"] is not None and q["shape"] is None:
                    x0, y0 = max(ax0, bx0) - pad, max(ay0, by0) - pad
                    x1, y1 = min(ax1, bx1) + pad, min(ay1, by1) + pad
                    n = 0
                    yy = y0
                    while yy <= y1:
                        xx = x0
                        while xx <= x1:
                            if inside(p["shape"], xx, yy):
                                n += 1
                            xx += 0.5
                        yy += 0.5
                    return (ix, iy) if n else None
                if p["shape"] is not None and q["shape"] is not None:
                    return (ix, iy)
            return (ix, iy)

        bx = self.boxes
        for i in range(len(bx)):
            for j in range(i + 1, len(bx)):
                a, b = bx[i], bx[j]
                if a["owner"] == b["owner"]:
                    continue
                h = hit(a, b)
                if h:
                    issues.append(f"  overlap  {a['kind']}:{a['label'][:22]!s:<22} x {b['kind']}:{b['label'][:22]!s:<22}"
                                  f" {h[0]:.1f} x {h[1]:.1f} at ({max(a['r'][0], b['r'][0]):.0f},"
                                  f"{max(a['r'][1], b['r'][1]):.0f})")
        # containment: everything inside its panel (2 units in from the edge); flow marks clear of all panels
        for b in bx:
            p = b["panel"]
            x0, y0, x1, y1 = b["r"]
            if p == "gutter":
                g = self.gutter_tol
                for pn, (px, py, pw, ph) in self.panels.items():
                    if x1 > px - g and x0 < px + pw + g and y1 > py - g and y0 < py + ph + g:
                        issues.append(f"  gutter mark {b['label']} within {g} of panel {pn}")
            elif p in self.panels:
                px, py, pw, ph = self.panels[p]
                if x0 < px + 2 or y0 < py + 2 or x1 > px + pw - 2 or y1 > py + ph - 2:
                    issues.append(f"  leaves panel {p}: {b['kind']}:{b['label']} {tuple(round(v, 1) for v in b['r'])}")
        # lines that move (the ceiling line) must not cross any text anywhere on their travel
        for nm, x0, y0, x1, y1 in self.sweeps:
            for b in bx:
                if b["kind"] != "text":
                    continue
                bx0, by0, bx1, by1 = b["r"]
                if bx1 > x0 and bx0 < x1 and by1 > y0 and by0 < y1:
                    issues.append(f"  sweep {nm} crosses text {b['label']!r} at ({bx0:.0f},{by0:.0f})")
        issues += self.pad_issues
        print(f"[{name}] {len(issues)} issue(s)")
        for it in issues:
            print(it)
        if self.small:
            print(f"[{name}] text below {self.min_text}: {sorted(set(self.small))}")
        return len(issues) + len(self.small)


# ---------------------------------------------------------------------------------------------
# Building blocks


def arc(cx, cy, r, a0, a1):
    """SVG arc path, angles in degrees, 0 = up, clockwise."""
    def pt(a):
        t = math.radians(a)
        return cx + r * math.sin(t), cy - r * math.cos(t)
    x0, y0 = pt(a0)
    x1, y1 = pt(a1)
    large = 1 if (a1 - a0) > 180 else 0
    return f"M{x0:.2f},{y0:.2f} A{r},{r} 0 {large} 1 {x1:.2f},{y1:.2f}"


def panel(s, name, x, y, w, h, r=10):
    s.rect(x, y, w, h, fill=PANEL, stroke=EDGE, r=r)
    s.panels[name] = (x, y, w, h)
    s.cur = name
    s.spec("panel." + name, x, y, w, h, kind="panel")


def value_spec(s, name, x, baseline, text, size, weight=400, anchor="middle", reserve=None, note=None):
    """A value readout's typing window: the reserved text width + 2, from cap height to baseline + 3."""
    x0, x1 = span(x, text, size, weight, 0, anchor, reserve)
    ex = {"kind": "value", "baseline": baseline, "size": size, "anchor": anchor}
    if reserve:
        ex["widest"] = reserve
    ex["note"] = note or "double-click to type a value; tabular figures"
    s.spec(name, x0 - 2, baseline - round(size * 0.75) - 2, x1 - x0 + 4, round(size * 0.75) + 5, **ex)


def knob(s, name, cx, cy, body, ring, frac, sw=3, label=None, value=None, label_y=None, value_y=None,
         size=8.5, vsize=10, oneline_y=None, dim=False, extra_ring=None, vreserve=None, **spec_extra):
    """A knob: value ring (track + value arc) round a body with a pointer.

    Label and value sit on absolute baselines (label_y, value_y) so whole rows share them.
    oneline_y puts "LABEL value" on one line instead (compact view), laid out for the widest
    value so the label never moves."""
    op = DIM_OP if dim else 1
    s.path(arc(cx, cy, ring, -135, 135), stroke=WELL, sw=sw, opacity=op)
    if frac > 0.002:
        s.path(arc(cx, cy, ring, -135, -135 + 270 * frac), stroke=DARK, sw=sw, opacity=op)
    s.circle(cx, cy, body, fill=CTRL, stroke=EDGE, sw=1.2, opacity=1)
    a = math.radians(-135 + 270 * frac)
    s.line(cx + body * 0.35 * math.sin(a), cy - body * 0.35 * math.cos(a),
           cx + body * 0.85 * math.sin(a), cy - body * 0.85 * math.cos(a), stroke=INK, sw=2, opacity=op)
    outer = max(ring + sw / 2, extra_ring[1] if extra_ring else 0)
    s.box("knob", name, cx - outer, cy - outer, cx + outer, cy + max(body, outer * 0.7072) + 0.5,
          shape=("knob", cx, cy, body, ring, sw, extra_ring), label=name)
    ex = {"kind": "knob", "centre": [cx, cy], "body_d": body * 2, "ring_r": ring, "ring_w": sw}
    fill = DIM
    if oneline_y is not None and label:
        lw = tw(label, size, 600, 0.5)
        vw = max(tw(value, vsize, 500), tw(vreserve, vsize, 500) if vreserve else 0)
        x0 = cx - (lw + 4 + vw) / 2
        s.text(x0, oneline_y, label, size=size, fill=fill, weight=600, spacing=0.5, owner=name + ".label",
               opacity=op)
        s.text(x0 + lw + 4, oneline_y, value, size=vsize, weight=500, owner=name + ".label", opacity=op,
               reserve=vreserve)
        ex["label_value_baseline"] = oneline_y
        ex["label_x"] = round(x0, 1)
        ex["value_x"] = round(x0 + lw + 4, 1)
        value_spec(s, name + ".value", x0 + lw + 4, oneline_y, value, vsize, 500, "start", vreserve)
    else:
        if label:
            s.text(cx, label_y, label, size=size, fill=fill, anchor="middle", weight=600, spacing=1,
                   owner=name + ".label", opacity=op)
            ex["label_baseline"] = label_y
        if value:
            s.text(cx, value_y, value, size=vsize, anchor="middle", owner=name + ".value", opacity=op,
                   reserve=vreserve)
            ex["value_baseline"] = value_y
            value_spec(s, name + ".value", cx, value_y, value, vsize, 400, "middle", vreserve)
    ex.update(spec_extra)
    s.spec(name, cx - ring, cy - ring, ring * 2, ring * 2, **ex)


def key(s, name, x, y, w, h, label, on=False, size=8, led=False, icon=None, dim=False, note=None):
    op = DIM_OP if dim else 1
    s.rect(x, y, w, h, fill=DARK if on else CTRL, stroke=EDGE, r=4, opacity=op)
    tx = x + w / 2
    left = x
    if led:
        s.circle(x + 9, y + h / 2, 2.6, fill=CTRL if on else WELL, stroke="none", opacity=op)
        tx += 5
        left = x + 9 + 2.6 + 4 - s.min_pad          # text keeps 4 from the lamp
    lw = tw(label, size, 600)
    if icon == "reset":
        ix = tx - (lw + 12) / 2 + 4
        tx += 6
        s.path(arc(ix, y + h / 2, 3.6, -300, 30), stroke=CTRL if on else INK, sw=1.3)
        s.path(f"M{ix - 3.4},{y + h / 2 - 4.8} L{ix - 3.3},{y + h / 2 - 1.6} L{ix - 0.3},{y + h / 2 - 2.0}",
               stroke=CTRL if on else INK, sw=1.2)
        s.fit(name, ix - 3.6, tx + lw / 2, x, x + w)
    else:
        s.fit(name, tx - lw / 2, tx + lw / 2, max(left, x), x + w)
    s.text(tx, y + h / 2 + size * 0.36, label, size=size, fill=CTRL if on else INK, anchor="middle", weight=600,
           owner=name, opacity=op)
    s.box("ctrl", name, x, y, x + w, y + h, label=name)
    ex = {"kind": "key", "lamp": led, "state": "on" if on else "off", "label_size": size,
          "label_baseline": round(y + h / 2 + size * 0.36, 2)}
    if dim:
        ex["drawn"] = "disabled"
    if note:
        ex["note"] = note
    s.spec(name, x, y, w, h, **ex)


def icon_key(s, name, x, y, w, h, kind, note=None, dim=False):
    op = DIM_OP if dim else 1
    s.rect(x, y, w, h, fill=CTRL, stroke=EDGE, r=4, opacity=op)
    cx, cy = x + w / 2, y + h / 2
    k = min(w, h) / 24.0
    if kind == "prev":
        s.path(f"M{cx + 2.5 * k},{cy - 5 * k} L{cx - 2.5 * k},{cy} L{cx + 2.5 * k},{cy + 5 * k}", stroke=INK, sw=1.8)
    elif kind == "next":
        s.path(f"M{cx - 2.5 * k},{cy - 5 * k} L{cx + 2.5 * k},{cy} L{cx - 2.5 * k},{cy + 5 * k}", stroke=INK, sw=1.8)
    elif kind == "save":
        s.path(f"M{cx - 6 * k},{cy + 1 * k} L{cx - 6 * k},{cy + 6 * k} L{cx + 6 * k},{cy + 6 * k} "
               f"L{cx + 6 * k},{cy + 1 * k}", stroke=INK, sw=1.5)
        s.path(f"M{cx},{cy - 7 * k} L{cx},{cy + 2 * k} M{cx - 3.5 * k},{cy - 1.5 * k} L{cx},{cy + 2 * k} "
               f"L{cx + 3.5 * k},{cy - 1.5 * k}", stroke=INK, sw=1.5)
    elif kind == "compact":
        s.rect(cx - 7 * k, cy - 6 * k, 14 * k, 12 * k, fill="none", stroke=INK, r=1.5, sw=1.3)
        s.rect(cx - 7 * k, cy + 1 * k, 14 * k, 5 * k, fill=INK, stroke=INK, r=1, sw=1)
    elif kind == "full":
        s.rect(cx - 7 * k, cy - 6 * k, 14 * k, 12 * k, fill="none", stroke=INK, r=1.5, sw=1.2)
        s.rect(cx - 7 * k, cy - 6 * k, 14 * k, 8 * k, fill=INK, stroke=INK, r=1, sw=1)
    elif kind == "gear":   # About and settings: a gear, so users find the settings there
        pts = []
        for i in range(8):
            a = math.radians(i * 45)
            for da, rr in ((-14, 5.2), (-9, 7.2), (9, 7.2), (14, 5.2)):
                b = a + math.radians(da)
                pts.append((cx + rr * k * math.sin(b), cy - rr * k * math.cos(b)))
        s.path("M" + " L".join(f"{px:.2f},{py:.2f}" for px, py in pts) + " Z", fill=INK, stroke=INK, sw=0.6)
        s.circle(cx, cy, round(2.2 * k, 2), fill=CTRL, stroke=CTRL, sw=0.6)
    elif kind == "expand":
        s.path(f"M{cx - 5},{cy + 5} L{cx + 5},{cy - 5} M{cx + 0.5},{cy - 5} L{cx + 5},{cy - 5} L{cx + 5},{cy - 0.5} "
               f"M{cx - 5},{cy + 0.5} L{cx - 5},{cy + 5} L{cx - 0.5},{cy + 5}", stroke=INK, sw=1.4, opacity=op)
    elif kind == "restore":
        s.path(f"M{cx - 6},{cy + 6} L{cx - 1.5},{cy + 1.5} M{cx - 5},{cy + 1.5} L{cx - 1.5},{cy + 1.5} "
               f"L{cx - 1.5},{cy + 5} M{cx + 6},{cy - 6} L{cx + 1.5},{cy - 1.5} M{cx + 5},{cy - 1.5} "
               f"L{cx + 1.5},{cy - 1.5} L{cx + 1.5},{cy - 5}", stroke=INK, sw=1.4)
    s.box("ctrl", name, x, y, x + w, y + h, label=name)
    ex = {"kind": "icon key", "icon": kind}
    if note:
        ex["note"] = note
    s.spec(name, x, y, w, h, **ex)


def power_icon(s, cx, cy, r, sw=1.6, color=INK):
    s.path(arc(cx, cy, r, 35, 325), stroke=color, sw=sw)
    s.line(cx, cy - r - 1.5, cx, cy - r * 0.15, stroke=color, sw=sw)


def bypass_key(s, name, x, y, w, h, size):
    s.rect(x, y, w, h, fill=CTRL, stroke=EDGE, r=h / 2)
    lw = tw("BYPASS", size, 600, 0.5)
    ir = h * 0.2
    gx = x + (w - (2 * ir + 6 + lw)) / 2
    power_icon(s, gx + ir, y + h / 2 + 0.5, ir, sw=1.4)
    s.text(gx + 2 * ir + 6, y + h / 2 + size * 0.36, "BYPASS", size=size, weight=600, spacing=0.5, owner=name)
    s.fit(name, gx, gx + 2 * ir + 6 + lw, x, x + w)
    s.box("ctrl", name, x, y, x + w, y + h, label=name)
    s.spec(name, x, y, w, h, kind="key", label_size=size,
           note="power icon + word; while on, the rest of the UI dims")


def power(s, name, x, y, on=True, w=26, h=14):
    s.rect(x, y, w, h, fill=WELL, stroke=EDGE, r=h / 2)
    cx = x + w - h / 2 if on else x + h / 2
    s.circle(cx, y + h / 2, h / 2 - 2, fill=DARK if on else CTRL, stroke=EDGE)
    s.box("ctrl", name, x, y, x + w, y + h, label=name)
    s.spec(name, x, y, w, h, kind="power switch", state="on" if on else "off")


def tube(s, x, y, w, h, frac, from_top=False, segments=0, hold=None):
    """Meter tube: segmented (GR) or a bar with an optional peak-hold line."""
    s.rect(x, y, w, h, fill=WELL, stroke=EDGE, r=2)
    if segments:
        gap = 2
        seg = (h - gap * (segments + 1)) / segments
        lit = round(segments * frac)
        for i in range(segments):
            sy = y + gap + i * (seg + gap)
            on = i < lit if from_top else i >= segments - lit
            s.rect(x + 2, sy, w - 4, seg, fill=DARK if on else CTRL, stroke="none", r=1)
        return seg
    frac = max(0.0, min(1.0, frac))
    fh = h * frac
    fy = y if from_top else y + h - fh
    s.rect(x + 1, fy, w - 2, fh, fill=DARK, stroke="none", r=1)
    if hold is not None:
        hy = y + h * (1 - max(0.0, min(1.0, hold)))
        s.line(x + 0.5, hy, x + w - 0.5, hy, stroke=INK, sw=1.4)


def chevron(s, name, x, y, direction="right", size=4.0, panel="gutter", owner=None):
    if direction == "up":
        d = f"M{x - size},{y + size / 2} L{x},{y - size / 2} L{x + size},{y + size / 2}"
        r = (x - size - 0.8, y - size / 2 - 0.8, x + size + 0.8, y + size / 2 + 0.8)
    elif direction == "down":
        d = f"M{x - size},{y - size / 2} L{x},{y + size / 2} L{x + size},{y - size / 2}"
        r = (x - size - 0.8, y - size / 2 - 0.8, x + size + 0.8, y + size / 2 + 0.8)
    elif direction == "left":
        d = f"M{x + size / 2},{y - size} L{x - size / 2},{y} L{x + size / 2},{y + size}"
        r = (x - size / 2 - 0.8, y - size - 0.8, x + size / 2 + 0.8, y + size + 0.8)
    else:
        d = f"M{x - size / 2},{y - size} L{x + size / 2},{y} L{x - size / 2},{y + size}"
        r = (x - size / 2 - 0.8, y - size - 0.8, x + size / 2 + 0.8, y + size + 0.8)
    s.path(d, stroke=DIM, sw=1.6)
    s.box("mark", owner or name, *r, label=name, panel=panel)


def segmented(s, name, y, widths, h, labels, sel, size=8, gap=2, caption=None, cap_gap=8, cap_size=8,
              centre=None, x=None, note=None):
    """A row of separate selector buttons (one tooltip each). With centre set, the BUTTONS are
    centred on that x and the caption hangs to their left."""
    n = len(labels)
    row_w = sum(widths) + (n - 1) * gap
    if centre is not None:
        x = round(centre - row_w / 2)
    bx = x
    for i, lab in enumerate(labels):
        bw = widths[i]
        on = i == sel
        s.rect(bx, y, bw, h, fill=DARK if on else CTRL, stroke=EDGE, r=3)
        bn = f"{name}.{lab.lower().replace(' ', '_')}"
        s.text(bx + bw / 2, y + h / 2 + size * 0.36, lab, size=size, fill=CTRL if on else INK,
               anchor="middle", weight=600, owner=bn)
        lw = tw(lab, size, 600)
        s.fit(bn, bx + bw / 2 - lw / 2, bx + bw / 2 + lw / 2, bx, bx + bw)
        s.box("ctrl", bn, bx, y, bx + bw, y + h, label=bn)
        s.spec(bn, bx, y, bw, h, kind="selector button", state="selected" if on else "normal",
               label_size=size, label_baseline=round(y + h / 2 + size * 0.36, 2))
        bx += bw + gap
    if caption:
        cap_w = tw(caption, cap_size, 600, 1)
        cx = x - cap_gap - cap_w
        s.text(cx, y + h / 2 + cap_size * 0.36, caption, size=cap_size, fill=DIM, weight=600, spacing=1,
               owner=name + ".caption")
        s.spec(name + ".caption", cx, y, cap_w, h, kind="caption", baseline=round(y + h / 2 + cap_size * 0.36, 2),
               right_edge=x - cap_gap)
    ex = {"kind": "selector row", "buttons": n, "button_w": list(widths), "gap": gap}
    if centre is not None:
        ex["centred_on"] = centre
    if note:
        ex["note"] = note
    s.spec(name, x, y, row_w, h, **ex)
    return x


def title(s, name, x, y, txt, size=10):
    s.text(x, y, txt, size=size, weight=700, spacing=1.5, owner=name)


def caption(s, x, y, txt, size=8, anchor="start", fill=DIM, spacing=1, owner=None, opacity=1):
    return s.text(x, y, txt, size=size, fill=fill, weight=600, anchor=anchor, spacing=spacing, owner=owner,
                  opacity=opacity)


def note(s, x, y, txt, size=8.5, anchor="start"):
    s.text(x, y, txt, size=size, fill=NOTE, anchor=anchor, check=False)


def activity_meter(s, name, cx, y, cap, value, frac, bar_w, size=8, h=6, vsize=None, scale="0..10 dB",
                   reserve=None, dim=False):
    """Caption + small horizontal bar + value, centred on cx (module footers). The group is laid
    out for the widest value, so the bar never moves."""
    vsize = vsize or size
    op = DIM_OP if dim else 1
    cw = tw(cap, size, 600, 1)
    vw = max(tw(value, vsize, 400), tw(reserve, vsize, 400) if reserve else 0)
    total = cw + 8 + bar_w + 8 + vw
    bx = round(cx - total / 2 + cw + 8)              # bar on whole units, caption 8 left of it
    by = round(y - size * 0.36 - h / 2)              # bar centred on the caption's x-height
    x0 = bx - 8 - cw
    caption(s, x0, y, cap, size=size, owner=name + ".caption", opacity=op)
    s.rect(bx, by, bar_w, h, fill=WELL, stroke=EDGE, r=h / 2, opacity=op)
    if frac > 0:
        s.rect(bx + 1, by + 1, max(2, (bar_w - 2) * frac), h - 2, fill=DARK, stroke="none", r=1, opacity=op)
    s.box("ctrl", name, bx, by, bx + bar_w, by + h, label=name)
    s.text(bx + bar_w + 8, y, value, size=vsize, owner=name + ".value", opacity=op, reserve=reserve)
    s.spec(name, bx, by, bar_w, h, kind="activity meter", caption_right=bx - 8, value_x=bx + bar_w + 8,
           baseline=round(y, 2), scale=scale + ", fills left to right", widest_value=reserve or value)


# ---------------------------------------------------------------------------------------------
# History graph (UI-SPEC 8: two slopes, 0..-12 dB top half, -12..-36 dB bottom half)

HIST_LINES = (0, -3, -6, -9, -12, -18, -24, -30)
PILL_W, PILL_H, PILL_DROP = 30, 13, 9


def history_y(db, top, bottom):
    mid = (top + bottom) / 2
    if db >= -12:
        return top + (-db / 12.0) * (mid - top)
    return mid + ((-db - 12) / 24.0) * (bottom - mid)


def make_history_data(n, seed=11):
    rnd = random.Random(seed)
    red, out, inp = [], [], []
    r = 0.0
    body = -9.0
    for _ in range(n):
        if rnd.random() < 0.075:
            r = max(r, rnd.uniform(1.2, 7.8))
        else:
            r = r * 0.90
        red.append(r)
        body += rnd.uniform(-0.6, 0.6)
        body = max(-12.0, min(-6.5, body))
        o = min(-1.0, body + r * 0.55 + rnd.uniform(0, 1.6))
        out.append(o)
        inp.append(min(0.0, o + r))
    return red, out, inp


def peak_labels(red, pts, x0, x1, bottom, seconds=8.0):
    """UI-SPEC 8 peak labels: per finished 2.5 s segment the deepest peak (filled) and the lightest
    (outlined). A pill is skipped if it would overlap another (4 padding) or cross the reduction
    trace; a lightest pill also needs 48 units (centre to centre) from every other pill."""
    n = len(red) - 1
    seg = round(n * 2.5 / seconds)
    peaks = [i for i in range(1, n) if red[i] > red[i - 1] + 0.3 and red[i] >= red[i + 1]]
    deep, light = [], []
    for k in range(n // seg):                     # the newest, unfinished segment waits
        cand = [i for i in peaks if k * seg + 2 <= i < (k + 1) * seg - 2]
        if not cand:
            continue
        d = max(cand, key=lambda i: red[i])
        if red[d] >= 0.5:
            deep.append(d)
        lt = min(cand, key=lambda i: red[i])
        if len(cand) >= 2 and red[d] - red[lt] >= 1.0:
            light.append(lt)

    def rect(i):
        px, py = pts[i]
        return px - PILL_W / 2, py + PILL_DROP, px + PILL_W / 2, py + PILL_DROP + PILL_H

    def crosses(i):
        rx0, ry0, rx1, ry1 = rect(i)
        for (xa, ya), (xb, yb) in zip(pts, pts[1:]):
            if xb < rx0 - 1 or xa > rx1 + 1:
                continue
            if max(ya, yb) >= ry0 - 1 and min(ya, yb) <= ry1 + 1:
                return True
        return False

    placed = []

    def ok(i, spacing=0):
        rx0, ry0, rx1, ry1 = rect(i)
        if rx0 < x0 + 2 or rx1 > x1 - 2 or ry1 > bottom - 2 or crosses(i):
            return False
        for j, _ in placed:
            qx0, qy0, qx1, qy1 = rect(j)
            if rx0 < qx1 + 4 and rx1 > qx0 - 4 and ry0 < qy1 + 4 and ry1 > qy0 - 4:
                return False
            if spacing and abs(pts[i][0] - pts[j][0]) < spacing:
                return False
        return True

    for i in deep:
        if ok(i):
            placed.append((i, True))
    for i in light:
        if ok(i, spacing=48):
            placed.append((i, False))
    return placed


def history(s, x0, x1, top, bottom, label_x, label_size=8, ceiling_db=-1.0):
    n = int(x1 - x0) // 2
    red, out, inp = make_history_data(n + 1)
    pts_out, pts_red, pts_in = [], [], []
    for i in range(n + 1):
        x = x0 + i / n * (x1 - x0)
        pts_out.append((x, history_y(max(-36, out[i]), top, bottom)))
        pts_in.append((x, history_y(max(-36, inp[i]), top, bottom)))
        pts_red.append((x, history_y(-red[i], top, bottom)))
    # 1. level fills
    s.path(f"M{x0},{bottom} " + " ".join(f"L{x:.1f},{y:.1f}" for x, y in pts_in) + f" L{x1},{bottom} Z",
           fill="#d2d2d2", stroke="none", opacity=0.9)
    s.path(f"M{x0},{bottom} " + " ".join(f"L{x:.1f},{y:.1f}" for x, y in pts_out) + f" L{x1},{bottom} Z",
           fill="#a9a9a9", stroke="none", opacity=0.95)
    # 2. dB grid as a low-contrast overlay ABOVE the fills: every labelled line crosses the whole plot
    for db in HIST_LINES:
        y = history_y(db, top, bottom)
        strong = db in (0, -12)
        s.line(x0, y, x1, y, stroke=GRID, sw=1.2 if strong else 1, dash=None if strong else "3 3",
               opacity=0.55 if strong else 0.38)
        s.text(label_x, y + 3, "0" if db == 0 else "−" + str(-db), size=label_size, fill=DIM, anchor="end",
               owner="hist.labels")
    # 3. traces and the ceiling
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pts_out), stroke="#808080", sw=0.8)
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pts_red), stroke=INK, sw=1.5)
    yc = history_y(ceiling_db, top, bottom)
    s.line(x0, yc, x1, yc, stroke=DIM, sw=1, dash="6 3")
    # 4. peak labels
    labels = peak_labels(red, pts_red, x0, x1, bottom)
    for i, filled in labels:
        px, py = pts_red[i]
        s.circle(px, py, 2, fill=INK, stroke="none")
        s.line(px, py, px, py + PILL_DROP, stroke=INK)
        s.rect(px - PILL_W / 2, py + PILL_DROP, PILL_W, PILL_H, fill=INK if filled else CTRL, stroke=INK, r=3)
        s.text(px, py + PILL_DROP + 9.6, f"−{red[i]:.1f}", size=8, fill=CTRL if filled else INK, anchor="middle",
               weight=600, check=False)
    grid = {f"{db} dB": round(history_y(db, top, bottom), 1) for db in HIST_LINES + (-36,)}
    return grid, [(round(pts_red[i][0], 1), f"−{red[i]:.1f}", "deepest" if f else "lightest") for i, f in labels]


# ---------------------------------------------------------------------------------------------
# Multiband: band cells + reduction lids + spectrum with what each band took away (UI-SPEC 9)

XOVER = (121, 1375, 6814)
XOVER_LABEL = ("121 Hz", "1.4 kHz", "6.8 kHz")
BANDS = ("LOW", "LOW MID", "HIGH MID", "HIGH")
BAND_RED = (4.2, 2.1, 2.9, 1.3)
TAKEN = ("#4a4a4a", 0.6)                # one 'taken away' fill (colour, opacity) for every band
LID = ("#5a5a5a", 0.35)                 # reduction lid fill (plus a solid 2-unit edge line)
AXIS_GAP = 10                           # minimum space between two frequency-axis labels
SPEC_RANGE = 48.0                       # plot level 0 .. -48 dB
SPEC_DB_LINES = (-12, -24, -36)


def multiband(s, name, wx, wy, ww, wh, cell_h, name_dy, value_dy, value_size, expanded=False):
    """Draw the multiband well. (wx, wy, ww, wh) is the well rect. Returns the geometry.

    The plot uses the same x as the History plot (64 to 520) and the same left label gutter (dB
    labels right-aligned at x 58). The band cells sit over the plot, their edges on the crossovers.
    Everything below the cell row is on ONE dB scale (0 at the plot top, -48 at the bottom): the
    gap between input and output (what each band took away) and the lids (each band's reduction,
    hanging from 0 dB), so a 12 dB lid reaches the -12 line."""
    s.rect(wx, wy, ww, wh, fill=WELL, stroke=EDGE, r=6)
    s.spec(name + ".well", wx, wy, ww, wh, kind="well")
    px0, px1 = wx + 32, wx + ww - 8               # 64 .. 520, as History
    label_x = px0 - 6                             # 58, as History

    def fx(f):
        return px0 + (math.log10(f) - math.log10(20)) / 3.0 * (px1 - px0)

    cy0 = wy + 4
    plot_top = cy0 + cell_h + 2
    label_base = wy + wh - 6
    bottom = label_base - 12
    h = bottom - plot_top
    per_db = h / SPEC_RANGE

    def dby(db):
        return plot_top - db * per_db

    edges = [20] + list(XOVER) + [20000]
    # 1. spectra (bands overlap a little at the crossovers, so the reduction blends instead of stepping)
    pin, pout = [], []
    n = 240
    for i in range(n + 1):
        t = i / n
        f = 20 * 10 ** (3 * t)
        base = 0.30 + 0.10 * math.sin(t * 9 + 0.5) + 0.05 * math.sin(t * 31) + 0.03 * math.sin(t * 77)
        if t < 0.08:
            base += (0.08 - t) * 3.0
        if t > 0.9:
            base += (t - 0.9) * 2.2
        lf = math.log10(f)
        wts = []
        for b in range(4):
            lo = 1.0 if b == 0 else 1 / (1 + math.exp(-(lf - math.log10(XOVER[b - 1])) / 0.035))
            hi = 1.0 if b == 3 else 1 / (1 + math.exp((lf - math.log10(XOVER[b])) / 0.035))
            wts.append(lo * hi)
        red_f = sum(w * r for w, r in zip(wts, BAND_RED)) / sum(wts)
        yin = plot_top + h * ((0.20 if expanded else 0.22) + 0.55 * base)
        yout = yin + red_f * per_db                 # true to the plot's dB scale
        x = px0 + t * (px1 - px0)
        pin.append((x, min(bottom - 2, yin)))
        pout.append((x, min(bottom - 1, yout)))
    s.path(f"M{px0},{bottom} " + " ".join(f"L{x:.1f},{y:.1f}" for x, y in pout) + f" L{px1},{bottom} Z",
           fill="#b4b4b4", stroke="none", opacity=0.95)
    # what was taken away: ONE fill for every band (the legend's swatch); the band is told by the cells
    d = "M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pin) + " " + \
        " ".join(f"L{x:.1f},{y:.1f}" for x, y in reversed(pout)) + " Z"
    s.path(d, fill=TAKEN[0], stroke="none", opacity=TAKEN[1])
    # 2. grid as a low-contrast overlay above the fills: dotted dB lines; frequency lines when expanded
    grid = [50, 100, 200, 500, 1000, 2000, 5000, 10000] if expanded else []
    for f in grid:
        s.line(fx(f), plot_top, fx(f), bottom, stroke=GRID, sw=0.8, opacity=0.2)
    for db in SPEC_DB_LINES:
        s.line(px0, dby(db), px1, dby(db), stroke=GRID, sw=0.8, dash="2 3", opacity=0.45)
    # 3. traces
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pout), stroke=INK, sw=1.2)
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pin), stroke=DARK, sw=0.9, dash="4 3")
    # 4. reduction lids: a translucent overlay above the spectrum, hanging from 0 dB on the plot scale
    for i in range(4):
        a, b = fx(edges[i]), fx(edges[i + 1])
        lid = BAND_RED[i] * per_db
        s.rect(a + 1, plot_top, b - a - 2, lid, fill=LID[0], stroke="none", r=0, opacity=LID[1])
        s.line(a + 1, plot_top + lid, b - 1, plot_top + lid, stroke=INK, sw=2)
    for f in XOVER:
        s.line(fx(f), cy0 + cell_h + 1, fx(f), bottom, stroke=DIM, dash="3 3")
    # 5. band cells: name on the first line, live reduction on the second, both centred in the cell
    cells = {}
    for i in range(4):
        a, b = fx(edges[i]), fx(edges[i + 1])
        cx = (a + b) / 2
        cell = f"{name}.cell.{BANDS[i].lower().replace(' ', '_')}"
        s.rect(a + 1, cy0, b - a - 2, cell_h, fill=CTRL, stroke=EDGE, r=4)
        s.text(cx, cy0 + name_dy, BANDS[i], size=8, fill=DIM, anchor="middle", weight=700, spacing=0.8,
               owner=cell)
        s.text(cx, cy0 + value_dy, f"−{BAND_RED[i]:.1f}", size=value_size, anchor="middle", weight=600,
               owner=cell, reserve="−00.0")
        s.box("ctrl", cell, a + 1, cy0, b - 1, cy0 + cell_h, label=cell)
        s.spec(cell, a + 1, cy0, b - a - 2, cell_h, kind="band cell", centre_x=cx,
               name_baseline=cy0 + name_dy, value_baseline=cy0 + value_dy,
               shows="band name (8, bold, centred) over live reduction dB (centred, widest '−00.0')")
        cells[BANDS[i]] = (round(a + 1, 1), round(b - a - 2, 1), round(cx, 1))
    # the cells' unit, in the label gutter on the value baseline
    caption(s, label_x, cy0 + value_dy, "dB", anchor="end", spacing=0.5, owner=name + ".unit")
    s.spec(name + ".unit", label_x - tw("dB", 8, 600, 0.5), cy0 + value_dy - 6, tw("dB", 8, 600, 0.5), 6,
           kind="caption", baseline=cy0 + value_dy, right=label_x, note="unit of the cell values")
    # 6. axis labels: the ends and the crossover frequencies (bold) first; when expanded, decade labels
    #    only where they keep 12 units from every other label (their grid lines stay)
    placed = []

    def axis_label(x, lab, anchor, owner, bold=False):
        x0, x1 = span(x, lab, 8, 600 if bold else 400, 0, anchor)
        s.text(x, label_base, lab, size=8, fill=INK if bold else DIM, anchor=anchor, weight=600 if bold else 400,
               owner=owner)
        placed.append((x0, x1))

    axis_label(px0, "20", "start", name + ".axis")
    axis_label(px1, "20k", "end", name + ".axis")
    for f, lab in zip(XOVER, XOVER_LABEL):
        axis_label(fx(f), lab, "middle", name + ".xover." + lab, bold=True)
    dropped, decades = [], {}
    if expanded:
        for f, lab in ((50, "50"), (100, "100"), (200, "200"), (500, "500"), (1000, "1k"), (2000, "2k"),
                       (5000, "5k"), (10000, "10k")):
            x0, x1 = span(fx(f), lab, 8, 400, 0, "middle")
            if any(x0 < b + AXIS_GAP and x1 > a - AXIS_GAP for a, b in placed):
                dropped.append(lab)
                continue
            axis_label(fx(f), lab, "middle", name + ".axis." + lab)
            decades[lab] = round(fx(f), 1)
    for (a0, a1), (b0, b1) in itertools.combinations(sorted(placed), 2):
        s.gap(f"{name} axis labels", a1, b0, AXIS_GAP)
    # dB labels in the left gutter, as History: right-aligned at label_x, baseline = line y + 3
    for db in SPEC_DB_LINES:
        s.text(label_x, dby(db) + 3, "−" + str(-db), size=8, fill=DIM, anchor="end", owner=name + ".db")
    s.spec(name + ".cells", px0, cy0, px1 - px0, cell_h, kind="band cell row", value_size=value_size,
           name_baseline=cy0 + name_dy, value_baseline=cy0 + value_dy,
           note="cells follow the log frequency axis: edges at 20 Hz, 121 Hz, 1.4 kHz, 6.8 kHz, 20 kHz")
    s.spec(name + ".lids", px0, plot_top, px1 - px0, 12 * per_db, kind="reduction lids",
           scale=f"on the plot's dB scale ({per_db:.2f} per dB): a lid hangs from 0 dB (y {plot_top}) by the "
                 f"band's reduction; 12 dB reaches the -12 line (y {dby(-12):.1f})",
           layer="translucent overlay drawn above the spectrum traces, edge line solid")
    s.spec(name + ".plot", px0, plot_top, px1 - px0, h, kind="spectrum plot",
           axis="log 20 Hz..20 kHz", crossovers_hz=list(XOVER), axis_label_baseline=label_base,
           level=f"0..-48 dB, {per_db:.2f} per dB; dotted lines at -12/-24/-36, labels right-aligned at "
                 f"x {label_x} (left gutter, as History)",
           db_lines={str(db): round(dby(db), 1) for db in SPEC_DB_LINES},
           note="input dashed, output line over a filled area, the gap between them in one 'taken away' fill, "
                "all on the same dB scale; grid drawn above the fills" +
                ("" if expanded else "; no frequency grid at this height (the cells and crossovers structure it)"))
    return {"px0": px0, "px1": px1, "plot_top": plot_top, "bottom": bottom, "label_base": label_base,
            "per_db": per_db, "db_y": {db: dby(db) for db in SPEC_DB_LINES}, "cells": cells,
            "xover_x": [round(fx(f), 1) for f in XOVER], "dropped": dropped, "decades": decades,
            "grid_x": {f: round(fx(f), 1) for f in grid}, "cy0": cy0, "unit_base": cy0 + value_dy}


def legend(s, x, y, owner):
    s.line(x, y - 3, x + 14, y - 3, stroke=DARK, sw=1, dash="4 3")
    w = caption(s, x + 18, y, "IN", owner=owner)
    x2 = x + 18 + w + 12
    s.line(x2, y - 3, x2 + 14, y - 3, stroke=INK, sw=1.4)
    w = caption(s, x2 + 18, y, "OUT", owner=owner)
    x3 = x2 + 18 + w + 12
    s.rect(x3, y - 7, 12, 8, fill=TAKEN[0], stroke="none", r=1, opacity=TAKEN[1])
    w = caption(s, x3 + 16, y, "TAKEN AWAY", owner=owner)
    x4 = x3 + 16 + w + 12
    s.rect(x4, y - 7, 12, 8, fill=LID[0], stroke="none", r=0, opacity=LID[1])
    s.line(x4, y + 1, x4 + 12, y + 1, stroke=INK, sw=2)
    caption(s, x4 + 16, y, "LID", owner=owner)
    return {"in_line": x, "in_text": x + 18, "out_line": x2, "out_text": x2 + 18, "swatch": x3,
            "swatch_text": x3 + 16, "lid": x4, "lid_text": x4 + 16}


# =============================================================================================
# FULL VIEW (1120 x 720)
# =============================================================================================

# --- grid: 8-unit steps, 16 margin, 16 gutters ---------------------------------------------
W, H = 1120, 720
HEADER_H = 40
TOP = (56, 528)            # top band
BOT = (544, 704)           # bottom band (module row)
C1 = (16, 544)             # DISPLAY / LIFT + SOFT CLIP
C2 = (560, 864)            # TOWER: GAIN > LIMITER (Character, Style) > STEREO
C3 = (880, 1104)           # METERS + OUTPUT / PUNCH
PAD = 16                   # panel padding

# --- knob tiers (one size per tier). *_BODY is a RADIUS here; the doc and JSON give the body
#     DIAMETER (body_d = 2 x *_BODY) and the ring as a radius (ring_r) --------------------------
HERO_BODY, HERO_RING = 60, 84          # Gain
T2_BODY, T2_RING = 30, 40              # Character
T3_BODY, T3_RING = 19, 26              # every module knob, Stereo included

# --- header (0, 0, 1120, 40): every key 24 high at y 8 ---------------------------------------
HDR_Y, HDR_KH = 8, 24
WORDMARK_X, WORDMARK_BASE = 16, 27
BRAND_X, BRAND_BASE = 176, 27          # same baseline as the wordmark
PRESET_PREV = (404, 8, 24, 24)
PRESET_WIN = (432, 8, 256, 24)         # centred on the window centre line x 560
PRESET_NEXT = (692, 8, 24, 24)
PRESET_SAVE = (720, 8, 24, 24)
DELTA = (896, 8, 72, 24)               # starts on the METERS title x
VIEW_KEY = (976, 8, 24, 24)
ABOUT = (1004, 8, 24, 24)
BYPASS = (1036, 8, 68, 24)             # ends on the right margin
PRESET_CAT_WIDEST = "TRANSPARENT"      # widest factory category caption
PRESET_CAT_DRAWN = "TRANSPARENT"       # the wireframes draw the widest case:
PRESET_NAME_DRAWN = "Transparent Ceiling"   # factory preset #2, modified
PRESET_NAME_X = 522                    # 8 after the widest caption (444 + 70)

# --- display panel (16, 56, 528, 472) --------------------------------------------------------
DISPLAY = (16, 56, 528, 472)
LOUD_CAP_BASE = 80                     # captions (shared with the METERS title)
LOUD_VAL_BASE = 116                    # Integrated and the three stats share this baseline
INTEG_X, INTEG_SIZE = 30, 34
LOUD_WIDEST = "−00.0"                  # every loudness value is laid out for this (tabular)
LOUD_RULE_X = 174                      # centred between Integrated's LUFS (ends 164.1) and the stats
STATS_X = (184, 272, 360)              # 88 apart: about 18 between one unit and the next value
STAT_SIZE = 16
AUTO_RESET = (448, 72, 80, 20)         # loudness keys: right column, rows 72..92 and 96..116
RESET = (448, 96, 80, 20)
HIST_TITLE_BASE = 142                  # HISTORY title row 128..148
SECOND_X = 128                         # second item in a title row (Peak Labels, MB subtitle, legend)
PEAK_LABELS = (128, 128, 88, 20)       # History option, right after its title
RECOVERY_TRACK = (448, 135, 56, 6)     # read-only indicator, 5 segments, right end of the row
RECOVERY_SPEED = 0.3
HIST_WELL = (32, 152, 496, 172)
HIST_PLOT = (64, 160, 520, 320)        # x0, y0, x1, y1: 160 high, lines 20 apart; 0 dB 8 below the well top
HIST_LABEL_X = 58                      # dB labels right-aligned here, in a left gutter (both graphs)
MB_TITLE_BASE = 346                    # MULTIBAND title row 332..352
MB_EXPAND = (508, 332, 20, 20)
MB_WELL = (32, 356, 496, 156)
MB_CELL = (30, 11, 25, 13)             # cell height, name baseline dy, value baseline dy, value size
# expanded multiband (spectrum render)
MBX_TITLE_BASE = 170                   # MULTIBAND title row 156..176
MBX_RESTORE = (508, 156, 20, 20)
MBX_WELL = (32, 180, 496, 332)
MBX_CELL = (36, 12, 30, 16)

# --- tower (560, 56, 304, 648), every control above the divider centred on the axis x 712 -----
TOWER = (560, 56, 304, 648)
AXIS = 712
GAIN_C = (712, 180)
GAIN_TICKS = (89, 96)                  # major ticks r 89..96, minor r 90..93
GAIN_NUM_R = 105
GAIN_LABEL_BASE, GAIN_VALUE_BASE = 274, 296
DC_KEY = (600, 308, 104, 24)           # left: towards the pre rack (signal: Gain > DC > Lift)
GM_KEY = (720, 308, 104, 24)           # right: towards Output, which it moves
LIMITER_RULE_Y = 344
LIMITER_TITLE_BASE = 367
CHAR_C = (712, 418)
CHAR_ENDS_BASE = 446                   # LOUD / SMOOTH at the ring ends
ROW_LABEL_BASE, ROW_VALUE_BASE = 462, 476   # shared: CHARACTER and the meter labels/values
KEY_ROW_Y, KEY_ROW_H = 490, 20              # shared: STYLE row and the TRUE PEAK row (centre y 500)
SEL_SHORT, SEL_LONG = 42, 60           # selector buttons (full): short words 42, BALANCED 60; all 20 high
SEL_H = 20
STYLE_W = (SEL_SHORT, SEL_LONG, SEL_SHORT, SEL_SHORT)
TOWER_DIVIDER_Y = 536                  # centre of the band gutter; STEREO below it
LIM_BRACKET_X = 568                    # limiter bracket: joins LIMITER and STEREO (one stage)

# --- meters + output (880, 56, 224, 472): GR | IN . ruler . OUT | fader -----------------------
# GR (the limiter's own scale, 0..-12) stands apart on the left, next to the limiter tower. IN and
# OUT are a pair on ONE dBFS ruler (0..-20, the fader's ruler), drawn once between them, so 0 dBFS
# is the same row on both. IN is after Gain: what goes over 0 dBFS shows in the readout above IN.
METERS = (880, 56, 224, 472)
MET_TITLE_BASE = 80
SCALE_TOP, SCALE_BOT = 104, 440        # every scale: 5 labelled rows 84 apart
OVER = 8                               # fader track runs 8 past each end of the scale
GR_SCALE_X = 912                       # GR labels right-aligned: 0 / -3 / -6 / -9 / -12 dB
GR_TUBE = (916, 104, 28, 336)          # 24 segments, 0.5 dB each
IN_BARS = (964, 973)                   # two 6-wide bars, 3 apart; 20 right of GR
IO_RULER_X = 992                       # shared IN/OUT ruler, labels centred (0/-5/-10/-15/-20)
OUT_BARS = (1005, 1014)
OVER_LAMP_Y, OVER_LAMP_H = 94, 5       # OUT over lamp across both bars, 5 above the tubes
IN_OVER_BASE = 99                      # IN over readout, centred over the IN bars, 8 high, level with the lamp
FADER_X = 1052                         # track centre; track (1050, 96, 4, 352); cap 14 right of OUT
FADER_CAP = (36, 16)
TRUE_PEAK = (944, 490, 96, 20)         # centred on the meters axis, under the IN | OUT pair
METER_AXIS = 992                       # METERS / PUNCH centre

# --- bottom band (y 544..704): shared module metrics -----------------------------------------
B_SW_Y = 560                           # power switch 26 x 14
B_TITLE = 571                          # title baseline
B_KNOB = 610                           # knob centre line
B_LABEL, B_VALUE = 644, 658
B_FOOT, B_FOOT_H = 666, 20             # footer row
B_FOOT_BASE = B_FOOT + B_FOOT_H / 2 + 8 * 0.36   # 678.88: every footer text (keys, captions, values)
LIFT = (16, 544, 256, 160)             # C1 split in two equal cards
CLIP = (288, 544, 256, 160)
PUNCH = (880, 544, 224, 160)
STEREO_KNOBS = (664, 760)              # axis -/+ 48
LINK_KEY = (684, 666, 56, 20)

OUTPUT_DB = -1.0                       # full view example; the compact view shows the default
OUTPUT_DEFAULT = -0.10
GR_DB = 3.4


def header_full(s):
    s.rect(0, 0, W, HEADER_H, fill=PANEL, stroke="none", r=0)
    s.line(0, HEADER_H, W, HEADER_H)
    s.panels["header"] = (0, 0, W, HEADER_H)
    s.cur = "header"
    s.spec("panel.header", 0, 0, W, HEADER_H, kind="panel")
    w = s.text(WORDMARK_X, WORDMARK_BASE, "LUFSMAXX", size=18, weight=700, spacing=3, owner="wordmark")
    s.spec("wordmark", WORDMARK_X, WORDMARK_BASE - 13, round(w), 13, kind="text", baseline=WORDMARK_BASE,
           size=18)
    w = s.text(BRAND_X, BRAND_BASE, "ANYMEANS", size=8, fill=DIM, weight=600, spacing=2, owner="brand")
    s.spec("brand", BRAND_X, BRAND_BASE - 6, round(w), 6, kind="text", baseline=BRAND_BASE, size=8)
    icon_key(s, "preset.prev", *PRESET_PREV, "prev")
    x, y, pw, ph = PRESET_WIN
    s.rect(x, y, pw, ph, fill=WELL, stroke=EDGE, r=5)
    s.box("ctrl", "preset.window", x, y, x + pw, y + ph)
    s.spec("preset.window", *PRESET_WIN, kind="preset window",
           note="category caption, name, modified dot, divider, menu chevron; click opens the preset menu")
    preset_parts(s, x, y, pw, ph, cat=(x + 12, 16, 8, 1, PRESET_CAT_WIDEST), name_x=PRESET_NAME_X,
                 name_base=16.5, name_size=12, dot_r=3, dot_gap=7, dot_dy=12.5, div_inset=28, div_pad=5,
                 chev=(19, 14, 9, 10, 15), chev_sw=1.6)
    icon_key(s, "preset.next", *PRESET_NEXT, "next")
    icon_key(s, "preset.save", *PRESET_SAVE, "save", note="saves; factory presets open Save As")
    key(s, "delta", *DELTA, "DELTA", led=True)
    icon_key(s, "view.compact", *VIEW_KEY, "compact", note="switches to the compact view")
    icon_key(s, "about", *ABOUT, "gear", note="About and settings")
    bypass_key(s, "bypass", *BYPASS, size=8)


def preset_parts(s, x, y, pw, ph, cat, name_x, name_base, name_size, dot_r, dot_gap, dot_dy, div_inset, div_pad,
                 chev, chev_sw):
    """Preset window insides. Drawn with the widest factory case (category TRANSPARENT, preset
    'Transparent Ceiling', modified), so the check covers it. cat = None drops the caption
    (compact). The name truncates with an ellipsis so the dot keeps 8 (compact 6) before the divider."""
    div_x = x + pw - div_inset
    if cat:
        cx, cb, csize, csp, widest = cat
        cw = s.text(cx, y + cb, PRESET_CAT_DRAWN, size=csize, fill=DIM, weight=700, spacing=csp,
                    owner="preset.window", reserve=widest)
        cw = max(cw, tw(widest, csize, 700, csp))
        s.spec("preset.category", cx, y + cb - round(csize * 0.75), cw, round(csize * 0.75), kind="caption",
               baseline=y + cb, size=csize, widest=widest,
               note="factory: START, TRANSPARENT, LOUD, CHARACTER, DELIVERY; user presets: USER. Laid out for "
                    "TRANSPARENT; the name starts 8 after it")
        s.gap("preset category > name", cx + cw, name_x, 8)
    nw = s.text(name_x, y + name_base, PRESET_NAME_DRAWN, size=name_size, owner="preset.window")
    dot_x = name_x + nw + dot_gap
    s.circle(dot_x, y + dot_dy, dot_r, fill=INK, stroke="none")
    end_pad = 8 if name_size >= 12 else 6
    max_w = div_x - end_pad - dot_r - dot_gap - name_x
    s.gap("preset modified dot > divider", dot_x + dot_r, div_x, end_pad)
    s.spec("preset.name", name_x, y + name_base - round(name_size * 0.75), round(max_w, 1),
           round(name_size * 0.75) + 3, kind="text", baseline=y + name_base, size=name_size, max_width=round(max_w, 1),
           note=f"truncates with an ellipsis at {max_w:.0f} wide, so the modified dot ({dot_gap} after the name) "
                f"keeps {end_pad} before the divider; drawn: 'Transparent Ceiling', the widest factory name")
    s.spec("preset.modified_dot", dot_x - dot_r, y + dot_dy - dot_r, 2 * dot_r, 2 * dot_r, kind="lamp",
           centre=[dot_x, y + dot_dy], note=f"radius {dot_r}, {dot_gap} after the name end; shown while modified")
    s.line(div_x, y + div_pad, div_x, y + ph - div_pad, stroke=EDGE)
    s.spec("preset.divider", div_x, y + div_pad, 0, ph - 2 * div_pad, kind="divider")
    a, m, b, y0, y1 = chev
    s.path(f"M{x + pw - a},{y + y0} L{x + pw - m},{y + y1} L{x + pw - b},{y + y0}", stroke=INK, sw=chev_sw)
    s.spec("preset.menu_chevron", x + pw - a, y + y0, a - b, y1 - y0, kind="icon", centre_x=x + pw - m)
    return {"name_x": name_x, "name_end": round(name_x + nw, 1), "dot_x": round(dot_x, 1), "div_x": div_x,
            "max_w": round(max_w, 1)}


def loudness_head(s):
    caption(s, 32, LOUD_CAP_BASE, "INTEGRATED", size=8.5, spacing=1.5, owner="loud.integrated")
    vr = INTEG_X + tw(LOUD_WIDEST, INTEG_SIZE, 300)          # values right-aligned in a fixed slot
    s.text(vr, LOUD_VAL_BASE, "−14.2", size=INTEG_SIZE, weight=300, anchor="end", owner="loud.integrated",
           reserve=LOUD_WIDEST)
    ux = vr + 6
    uw = s.text(ux, LOUD_VAL_BASE, "LUFS", size=11, fill=DIM, weight=600, spacing=1, owner="loud.integrated")
    s.spec("loud.integrated", 32, LOUD_CAP_BASE - 7, ux + uw - 32, LOUD_VAL_BASE - LOUD_CAP_BASE + 7,
           kind="readout", caption_baseline=LOUD_CAP_BASE, value_baseline=LOUD_VAL_BASE, value_size=INTEG_SIZE,
           value_right=round(vr, 1), unit_x=round(ux, 1), widest=LOUD_WIDEST,
           note="value light, tabular, right-aligned in a slot as wide as the widest value (from x 30); unit "
                "LUFS (11 high) 6 after the slot; '--' before anything is measured")
    s.line(LOUD_RULE_X, LOUD_CAP_BASE - 9, LOUD_RULE_X, LOUD_VAL_BASE, stroke=RULE)
    units = {}
    for x, cap, val, unit, nm in ((STATS_X[0], "SHORT-TERM", "−13.8", "LUFS", "short_term"),
                                  (STATS_X[1], "MOMENTARY", "−12.9", "LUFS", "momentary"),
                                  (STATS_X[2], "TRUE PEAK MAX", "−1.0", "dBTP", "true_peak_max")):
        caption(s, x, LOUD_CAP_BASE, cap, owner="loud." + nm)
        vr = x + tw(LOUD_WIDEST, STAT_SIZE)
        s.text(vr, LOUD_VAL_BASE, val, size=STAT_SIZE, anchor="end", owner="loud." + nm, reserve=LOUD_WIDEST)
        ux = vr + 4
        uw = s.text(ux, LOUD_VAL_BASE, unit, size=8, fill=DIM, weight=600, owner="loud." + nm)
        units[nm] = (round(vr, 1), round(ux, 1), round(ux + uw, 1))
        sw_ = max(ux + uw, x + tw(cap, 8, 600, 1)) - x
        s.spec("loud." + nm, x, LOUD_CAP_BASE - 7, sw_, LOUD_VAL_BASE - LOUD_CAP_BASE + 7, kind="readout",
               caption_baseline=LOUD_CAP_BASE, value_baseline=LOUD_VAL_BASE, value_size=STAT_SIZE,
               value_right=round(vr, 1), unit_x=round(ux, 1), widest=LOUD_WIDEST)
    for a, b in (("short_term", "momentary"), ("momentary", "true_peak_max")):
        s.gap(f"loudness {a} unit > {b} value", units[a][2], STATS_X[1 if a == "short_term" else 2], 16)
    key(s, "loud.auto_reset", *AUTO_RESET, "AUTO RESET", on=True, led=True)
    key(s, "loud.reset", *RESET, "RESET", icon="reset")
    return units


def history_row(s, disabled=False):
    title(s, "hist.title", 32, HIST_TITLE_BASE, "HISTORY")
    op = 0.4 if disabled else 1
    tx, ty, tw_, th = RECOVERY_TRACK
    w = tw("RECOVERY", 8, 600, 1)
    fw = tw("fast", 8)
    cap_x = tx - 6 - fw - 10 - w
    caption(s, cap_x, HIST_TITLE_BASE, "RECOVERY", owner="hist.recovery", opacity=op)
    s.text(tx - 6 - fw, HIST_TITLE_BASE, "fast", size=8, fill=DIM, owner="hist.recovery", opacity=op)
    # read-only: five segments lit from the fast end up to MeterFrame::speed; not draggable (tooltip only)
    gap = 1.5
    sw_ = (tw_ - 4 * gap) / 5
    lit = 0 if disabled else 1 + round(RECOVERY_SPEED * 4)
    for i in range(5):
        s.rect(tx + i * (sw_ + gap), ty, sw_, th, fill=DARK if i < lit else WELL, stroke=EDGE, r=1, sw=0.8,
               opacity=op)
    s.text(tx + tw_ + 6, HIST_TITLE_BASE, "slow", size=8, fill=DIM, owner="hist.recovery", opacity=op)
    s.box("ctrl", "hist.recovery", tx, ty, tx + tw_, ty + th)
    s.spec("hist.recovery", cap_x, HIST_TITLE_BASE - 7, (tx + tw_ + 6 + tw("slow", 8)) - cap_x, 9,
           kind="indicator (read-only)", track=list(RECOVERY_TRACK), segments=f"5 x {sw_:.0f} wide, {gap} apart",
           caption_x=round(cap_x, 1), fast_x=round(tx - 6 - fw, 1), slow_x=tx + tw_ + 6,
           hover_area="this rect (tooltip only)",
           note="read-only: segments light from the fast end up to MeterFrame::speed (0 fast .. 1 slow); not "
                "draggable; hover area = this rect (tooltip only); drawn disabled while MULTIBAND is expanded")
    key(s, "hist.peak_labels", *PEAK_LABELS, "PEAK LABELS", on=True, led=True, dim=disabled,
        note="History option, on by default; while MULTIBAND is expanded it keeps its state and is drawn "
             "disabled" if disabled else "History option, on by default")
    return cap_x, tx - 6 - fw


def display_full(s, state="default"):
    panel(s, "display", *DISPLAY)
    geo = {"units": loudness_head(s)}
    if state == "default":
        geo["recovery"] = history_row(s)
        x, y, w, h = HIST_WELL
        s.rect(x, y, w, h, fill=WELL, stroke=EDGE, r=6)
        s.spec("hist.well", x, y, w, h, kind="well")
        grid, labels = history(s, HIST_PLOT[0], HIST_PLOT[2], HIST_PLOT[1], HIST_PLOT[3], HIST_LABEL_X,
                               ceiling_db=OUTPUT_DB)
        geo["peak_labels"] = labels
        s.spec("hist.plot", HIST_PLOT[0], HIST_PLOT[1], HIST_PLOT[2] - HIST_PLOT[0], HIST_PLOT[3] - HIST_PLOT[1],
               kind="history plot", grid_y=grid, labels=f"right-aligned at x {HIST_LABEL_X}, 8 high",
               pill=[PILL_W, PILL_H, PILL_DROP],
               note="two-slope scale: 0..-12 dB top half, -12..-36 dB bottom half; grid drawn above the level "
                    "fills; dashed line = Output ceiling")
        title(s, "mb.title", 32, MB_TITLE_BASE, "MULTIBAND")
        caption(s, SECOND_X, MB_TITLE_BASE, "GAIN REDUCTION PER BAND", owner="mb.subtitle")
        icon_key(s, "mb.expand", *MB_EXPAND, "expand",
                 note="gives MULTIBAND the whole graph area; History folds to its title row")
        ch, nd, vd, vs = MB_CELL
        geo["mb"] = multiband(s, "mb", *MB_WELL, ch, nd, vd, vs)
    else:
        geo["recovery"] = history_row(s, disabled=True)
        s.line(32, 152, 528, 152, stroke=RULE)
        title(s, "mb.title", 32, MBX_TITLE_BASE, "MULTIBAND")
        geo["legend"] = legend(s, SECOND_X, MBX_TITLE_BASE, owner="mb.legend")
        icon_key(s, "mb.restore", *MBX_RESTORE, "restore", note="back to History + Multiband")
        ch, nd, vd, vs = MBX_CELL
        geo["mb"] = multiband(s, "mb", *MBX_WELL, ch, nd, vd, vs, expanded=True)
    return geo


def tower_full(s):
    panel(s, "tower", *TOWER)
    cx, cy = GAIN_C
    # hero gain: ticks, scale numbers, knob, label, value
    for i in range(21):
        a = math.radians(-135 + 270 * i / 20)
        r0, r1 = GAIN_TICKS if i % 5 == 0 else (GAIN_TICKS[0] + 1, GAIN_TICKS[0] + 4)
        s.line(cx + r0 * math.sin(a), cy - r0 * math.cos(a), cx + r1 * math.sin(a), cy - r1 * math.cos(a),
               stroke=DIM, sw=1.2 if i % 5 == 0 else 1)
    for v in (0, 5, 10, 15, 20):
        a = math.radians(-135 + 270 * v / 20)
        s.text(cx + GAIN_NUM_R * math.sin(a), cy - GAIN_NUM_R * math.cos(a) + 3, str(v), size=8.5, fill=DIM,
               anchor="middle", owner="gain.scale")
    knob(s, "gain", cx, cy, HERO_BODY, HERO_RING, 0.32, sw=4, extra_ring=GAIN_TICKS,
         scale=f"ticks r {GAIN_TICKS[0]}..{GAIN_TICKS[1]}, numbers 0/5/10/15/20 at r {GAIN_NUM_R} (8.5 high)",
         label_baseline=GAIN_LABEL_BASE, value_baseline=GAIN_VALUE_BASE, value_size=17)
    s.text(cx, GAIN_LABEL_BASE, "GAIN", size=12, fill=DIM, anchor="middle", weight=600, spacing=2.5,
           owner="gain.label")
    s.text(cx, GAIN_VALUE_BASE, "+6.40 dB", size=17, anchor="middle", owner="gain.value", reserve="+20.00 dB")
    value_spec(s, "gain.value", cx, GAIN_VALUE_BASE, "+6.40 dB", 17, reserve="+20.00 dB")
    key(s, "dc_filter", *DC_KEY, "DC FILTER", led=True,
        note="Gain > DC Filter > Lift: the stage right after Gain; the signal wire leaves from its left edge")
    key(s, "gain_match", *GM_KEY, "GAIN MATCH", led=True, note="while on, turning Gain moves Output the other way")
    # limiter: character + style. Solid rule = a new stage starts (Gain | Limiter)
    s.line(576, LIMITER_RULE_Y, 848, LIMITER_RULE_Y, stroke=RULE)
    s.spec("tower.rule", 576, LIMITER_RULE_Y, 272, 0, kind="rule", style="solid",
           note="solid rule = a new stage starts (Gain | Limiter)")
    title(s, "limiter.title", 576, LIMITER_TITLE_BASE, "LIMITER")
    ccx, ccy = CHAR_C
    knob(s, "character", ccx, ccy, T2_BODY, T2_RING, 0.2, label="CHARACTER", value="2.00",
         label_y=ROW_LABEL_BASE, value_y=ROW_VALUE_BASE, size=8.5, vsize=11, vreserve="10.00")
    caption(s, ccx - T2_RING - 6, CHAR_ENDS_BASE, "LOUD", anchor="end", spacing=0.5, owner="character.ends")
    caption(s, ccx + T2_RING + 6, CHAR_ENDS_BASE, "SMOOTH", spacing=0.5, owner="character.ends")
    s.items["character"]["ends"] = f"LOUD / SMOOTH at baseline {CHAR_ENDS_BASE}, 6 outside the ring"
    segmented(s, "style", KEY_ROW_Y, STYLE_W, SEL_H, ("OPEN", "BALANCED", "TIGHT", "HARD"), 1,
              caption="STYLE", centre=AXIS, note="the 4 buttons are centred on the Character axis; caption hangs "
                                                 "8 to their left")
    # stereo (part of the limiter; uses the bottom-band metrics). Dashed = a section of the same stage
    s.line(576, TOWER_DIVIDER_Y, 848, TOWER_DIVIDER_Y, stroke=RULE, dash="4 3")
    s.spec("tower.divider", 576, TOWER_DIVIDER_Y, 272, 0, kind="rule", style="dashed 4/3",
           note="dashed rule = a section inside the same stage (Limiter: Character, Style | Stereo)")
    title(s, "stereo.title", 576, B_TITLE, "STEREO")
    tx, sx = STEREO_KNOBS
    knob(s, "stereo.transient", tx, B_KNOB, T3_BODY, T3_RING, 0.2, label="TRANSIENT", value="20 %",
         label_y=B_LABEL, value_y=B_VALUE, vreserve="100 %")
    knob(s, "stereo.sustain", sx, B_KNOB, T3_BODY, T3_RING, 0.4, label="SUSTAIN", value="40 %",
         label_y=B_LABEL, value_y=B_VALUE, vreserve="100 %")
    lx, ly, lw, lh = LINK_KEY
    s.path(f"M{tx},{B_VALUE + 6} L{tx},{ly + lh / 2} L{lx - 4},{ly + lh / 2}", stroke=DIM, sw=1)
    s.path(f"M{sx},{B_VALUE + 6} L{sx},{ly + lh / 2} L{lx + lw + 4},{ly + lh / 2}", stroke=DIM, sw=1)
    key(s, "stereo.link", *LINK_KEY, "LINK", on=True, led=True,
        note="bracket joins it to both stereo knobs")


def meters_block(s, M, output_db):
    """GR | IN . ruler . OUT | fader. M holds one view's metrics. Returns the geometry."""
    top, bot, nrow = M["top"], M["bot"], M["rows"]
    span_ = bot - top
    rows = [top + span_ * i / (nrow - 1) for i in range(nrow)]
    ls, ldy = M["scale_size"], M["scale_dy"]
    bw, bgap = M["bar_w"], M["bar_gap"]
    # example: OUT between peaks at -4.0 dB under a -1 dB ceiling; IN = OUT + the reduction now
    out_fill, out_hold = (output_db - 3.0, output_db - 3.3), (output_db, output_db - 0.1)
    in_fill = tuple(f + GR_DB for f in out_fill)
    in_hold = tuple(h + GR_DB for h in out_hold)
    # GR: its own scale (0..-12 dB), ruler on its left, segments filling from the top
    x, w = M["gr_tube"]
    seg_h = tube(s, x, top, w, span_, GR_DB / 12, from_top=True, segments=M["gr_segments"])
    s.box("ctrl", "meter.gr", x, top, x + w, bot)
    for yy, lab in zip(rows, M["gr_labels"]):
        s.text(M["gr_scale_x"], yy + ldy, lab, size=ls, fill=DIM, anchor="end", owner="meter.gr.scale")
    s.spec("meter.gr", x, top, w, span_, kind="meter", segments=M["gr_segments"],
           segment=f"{seg_h:.2f} high, 2 apart, 2 in from each side", fills="from the top",
           scale=f"0..-12 dB (its own scale), labels {'/'.join(M['gr_labels'])} right-aligned at x {M['gr_scale_x']}",
           value="total reduction (MeterFrame::totalReductionDb)", note="click clears it")
    # IN and OUT bars, one dBFS scale (0 at the top row, -20 at the bottom row)
    def bars(nm, x0, fills, holds):
        for k, (f, hd) in enumerate(zip(fills, holds)):
            tube(s, x0 + k * (bw + bgap), top, bw, span_, (f + 20) / 20, hold=(hd + 20) / 20)
        return x0, 2 * bw + bgap
    ix, iw = bars("in", M["in_x"], in_fill, in_hold)
    ox, ow = bars("out", M["out_x"], out_fill, out_hold)
    # shared ruler, labels centred between the pair
    rx = M["ruler_x"]
    for yy, db in zip(rows, M["io_labels"]):
        s.text(rx, yy + ldy, "0" if db == 0 else "−" + str(-db), size=ls, fill=DIM, anchor="middle",
               owner="meter.io.ruler")
    lab_w = tw("−20", ls)
    s.gap("IN bars > shared ruler", ix + iw, rx - lab_w / 2, 4)
    s.gap("shared ruler > OUT bars", rx + lab_w / 2, ox, 4)
    s.spec("meter.io_ruler", rx - lab_w / 2, top - 6, lab_w, span_ + 9, kind="ruler", centre_x=rx,
           labels=[("0" if d == 0 else str(d)) for d in M["io_labels"]], label_size=ls,
           note=f"one dBFS ruler for IN, OUT and the Output fader: labels centred on x {rx}, baseline = row y + {ldy}")
    # IN over readout: the held post-Gain peak above 0 dBFS
    icx = ix + iw / 2
    over_txt = f"+{in_hold[0]:.1f}"
    s.text(icx, M["in_over_base"], over_txt, size=ls, anchor="middle", owner="meter.in.over", reserve="+00.0")
    value_spec(s, "meter.in.over", icx, M["in_over_base"], over_txt, ls, 400, "middle", "+00.0",
               note="readout, not typeable: the highest post-Gain peak above 0 dBFS, held until IN is clicked; "
                    "reads 0.0 while nothing went over")
    s.box("ctrl", "meter.in", ix, top, ix + iw, bot)
    s.spec("meter.in", ix, top, iw, span_, kind="meter", bars=f"two {bw}-wide bars, {bgap} apart", peak_hold=True,
           scale=f"0 dBFS at y {top} .. -20 at y {bot}, on the ruler it shares with OUT and the fader",
           source="MeterFrame::inputPeak: after Gain, so it often reaches 0 dBFS; the over readout above it says "
                  "by how much", note="click clears the peak hold and the over readout")
    lam_x, lam_y, lam_h = ox, M["lamp_y"], M["lamp_h"]
    s.rect(lam_x, lam_y, ow, lam_h, fill=CTRL, stroke=EDGE, r=1.5 if lam_h > 4 else 1)
    s.box("ctrl", "meter.out", ox, lam_y, ox + ow, bot)
    s.spec("meter.out", ox, top, ow, span_, kind="meter", bars=f"two {bw}-wide bars, {bgap} apart",
           over_lamp=[lam_x, lam_y, ow, lam_h], peak_hold=True,
           scale=f"0 dBFS at y {top} .. -20 at y {bot}, on the ruler it shares with IN and the fader",
           note="over lamp lights above 0 dBFS and holds until clicked; click clears lamp and holds")
    # Output fader, right of OUT; the ceiling line runs from the cap's left edge across the OUT bars
    fx_, (cw, ch), ov, tw_ = M["fader_x"], M["cap"], M["over"], M["track_w"]
    s.rect(fx_ - tw_ / 2, top - ov, tw_, span_ + 2 * ov, fill=WELL, stroke=EDGE, r=tw_ / 2)
    yc = top + (-output_db / 20.0) * span_
    cl0, cl1 = ox - M["ceil_out"], fx_ - cw / 2
    s.line(cl0, yc, cl1, yc, stroke=INK, sw=1, dash="2 2")
    s.sweep("ceiling line", cl0, top - 0.5, cl1, bot + 0.5)
    s.rect(fx_ - cw / 2, yc - ch / 2, cw, ch, fill=CTRL, stroke=EDGE, r=3 if ch > 12 else 2, sw=1.2)
    s.line(fx_ - cw / 2 + 4, yc, fx_ + cw / 2 - 4, yc, stroke=INK, sw=1.6 if ch > 12 else 1.4)
    s.box("ctrl", "output.fader", fx_ - cw / 2, top - ov, fx_ + cw / 2, bot + ov)
    s.gap("OUT bars > fader cap", ox + ow, fx_ - cw / 2, 8)
    s.spec("output.fader", fx_ - cw / 2, top - ov, cw, span_ + 2 * ov, kind="vertical fader",
           track=[fx_ - tw_ / 2, top - ov, tw_, span_ + 2 * ov], track_centre_x=fx_, cap=[cw, ch],
           travel=f"cap centre y {top} (0 dB) .. y {bot} (-20 dB), {span_} units, {span_ / 20:.1f} per dB, "
                  f"on the shared IN/OUT ruler",
           ceiling_line=f"dashed, from x {cl0} (2 before the OUT bars) to the cap's left edge, at the cap centre y",
           note="drag; Shift = fine (0.01 dB); double-click cap = default; following Gain while Gain Match is on")
    labels = {}
    for xx, lab in ((x + w / 2, "GR"), (icx, "IN"), (ox + ow / 2, "OUT"), (fx_, "OUTPUT")):
        M["label"](xx, lab)
        labels[lab] = xx
    return {"rows": rows, "labels": labels, "ceiling": (cl0, cl1, yc), "seg_h": seg_h, "gr_x": x + w / 2,
            "in": (ix, iw), "out": (ox, ow), "over_txt": over_txt}


def meters_full(s):
    panel(s, "meters", *METERS)
    title(s, "meters.title", 896, MET_TITLE_BASE, "METERS")

    def label(xx, lab):
        caption(s, xx, ROW_LABEL_BASE, lab, anchor="middle", owner="meters.label." + lab.lower())
        s.spec("meters.label." + lab.lower(), xx - tw(lab, 8, 600, 1) / 2, ROW_LABEL_BASE - 6, tw(lab, 8, 600, 1), 6,
               kind="caption", centre_x=xx, baseline=ROW_LABEL_BASE, size=8)

    geo = meters_block(s, {
        "top": SCALE_TOP, "bot": SCALE_BOT, "rows": 5, "scale_size": 8, "scale_dy": 3,
        "gr_tube": (GR_TUBE[0], GR_TUBE[2]), "gr_segments": 24, "gr_scale_x": GR_SCALE_X,
        "gr_labels": ("0", "−3", "−6", "−9", "−12"), "bar_w": 6, "bar_gap": 3,
        "in_x": IN_BARS[0], "out_x": OUT_BARS[0], "ruler_x": IO_RULER_X, "io_labels": (0, -5, -10, -15, -20),
        "in_over_base": IN_OVER_BASE, "lamp_y": OVER_LAMP_Y, "lamp_h": OVER_LAMP_H,
        "fader_x": FADER_X, "cap": FADER_CAP, "over": OVER, "track_w": 4, "ceil_out": 2, "label": label},
        OUTPUT_DB)
    gx = geo["gr_x"]
    s.text(gx, ROW_VALUE_BASE, f"−{GR_DB:.1f}", size=12, anchor="middle", weight=600, owner="meter.gr.value",
           reserve="−00.0")
    value_spec(s, "meter.gr.value", gx, ROW_VALUE_BASE, f"−{GR_DB:.1f}", 12, 600, reserve="−00.0",
               note="readout, not typeable: total reduction now")
    s.text(FADER_X, ROW_VALUE_BASE, f"−{-OUTPUT_DB:.2f} dB", size=11, anchor="middle", owner="output.value",
           reserve="−20.00 dB")
    value_spec(s, "output.value", FADER_X, ROW_VALUE_BASE, f"−{-OUTPUT_DB:.2f} dB", 11, reserve="−20.00 dB")
    key(s, "truepeak", *TRUE_PEAK, "TRUE PEAK", on=True, led=True)
    return geo


def module(s, name, rect, title_txt, on=True):
    panel(s, name, *rect)
    x, y = rect[0], rect[1]
    power(s, name + ".on", x + PAD, B_SW_Y, on=on)
    title(s, name + ".title", x + PAD + 26 + 8, B_TITLE, title_txt)


def bottom_full(s):
    # LIFT
    module(s, "lift", LIFT, "LIFT")
    cx = LIFT[0] + LIFT[2] / 2
    knob(s, "lift.amount", cx, B_KNOB, T3_BODY, T3_RING, 0.3, label="AMOUNT", value="+3.0 dB",
         label_y=B_LABEL, value_y=B_VALUE, vreserve="+10.0 dB")
    activity_meter(s, "lift.meter", cx, B_FOOT_BASE, "LIFTING", "+2.4 dB", 0.24, 64, reserve="+10.0 dB")
    s.items["lift.meter"]["note"] = "MeterFrame::liftDb: how much Lift is boosting now"
    # SOFT CLIP
    module(s, "clip", CLIP, "SOFT CLIP")
    cx = CLIP[0] + CLIP[2] / 2
    knob(s, "clip.mix", cx, B_KNOB, T3_BODY, T3_RING, 0.5, label="MIX", value="50 %",
         label_y=B_LABEL, value_y=B_VALUE, vreserve="100 %")
    segmented(s, "clip.shape", B_FOOT, (SEL_SHORT,) * 3, SEL_H, ("LOW", "MID", "HIGH"), 1, caption="SHAPE",
              centre=cx, note="the 3 buttons are centred on the Mix axis; caption hangs 8 to their left")
    # PUNCH (switched off here to show the disabled state: knob AND footer dim, catch reads 0)
    module(s, "punch", PUNCH, "PUNCH", on=False)
    cx = PUNCH[0] + PUNCH[2] / 2
    knob(s, "punch.amount", cx, B_KNOB, T3_BODY, T3_RING, 0.2, label="AMOUNT", value="40 %",
         label_y=B_LABEL, value_y=B_VALUE, dim=True, vreserve="200 %")
    activity_meter(s, "punch.catch", cx, B_FOOT_BASE, "CATCH", "0.0 dB", 0.0, 56, scale="0..6 dB (the bar "
                   "stops at 6; the number does not)", reserve="−00.0 dB", dim=True)
    s.items["punch.catch"]["note"] = ("MeterFrame::catchReductionDb: what the catch limiter after Punch takes "
                                      "back; dims with the module and reads 0.0 dB, bar empty, while Punch is off")
    # flow marks: Lift > Soft Clip > Limiter > Punch, Punch up to Output, Gain/DC wire into Lift
    s.cur = None
    chevron(s, "flow.lift_clip", (LIFT[0] + LIFT[2] + CLIP[0]) / 2, B_TITLE - 4)
    chevron(s, "flow.clip_limiter", (C1[1] + C2[0]) / 2, B_TITLE - 4)
    # limiter bracket inside the tower: joins LIMITER (Character, Style) and STEREO as one stage, so
    # the chevron from Soft Clip enters the limiter, not only Stereo
    bx_, by0, by1 = LIM_BRACKET_X, LIMITER_TITLE_BASE - 4, B_TITLE - 4
    s.path(f"M{bx_ + 4},{by0} L{bx_},{by0} L{bx_},{by1} L{bx_ + 4},{by1} M{TOWER[0] + 2},{by1} L{bx_},{by1}",
           stroke=DIM, sw=1.2)
    s.box("mark", "flow.limiter_bracket", bx_ - 0.6, by0 - 0.6, bx_ + 4, by1 + 0.6, panel="tower")
    s.box("mark", "flow.limiter_bracket", TOWER[0] + 2, by1 - 0.6, bx_, by1 + 0.6, panel="tower")
    s.spec("flow.limiter_bracket", TOWER[0] + 2, by0, bx_ + 4 - TOWER[0] - 2, by1 - by0, kind="flow mark",
           path=[[bx_ + 4, by0], [bx_, by0], [bx_, by1], [bx_ + 4, by1]], entry=[[TOWER[0] + 2, by1], [bx_, by1]],
           stroke="1.2 wide, solid",
           note="joins the LIMITER title (y 363) and the STEREO title (y 567): Character, Style and Stereo are one "
                "stage. The Soft Clip chevron enters it, so the path reads Soft Clip > Limiter > Punch")
    chevron(s, "flow.stereo_punch", (C2[1] + C3[0]) / 2, B_TITLE - 4)
    chevron(s, "flow.punch_output", METER_AXIS, (TOP[1] + BOT[0]) / 2, direction="up")
    # the wire: from a port on DC FILTER's left edge, out of the tower, down the DISPLAY|TOWER gutter,
    # along the band gutter and into LIFT. Dashed, with direction chevrons, so it never reads as a border.
    gx = (C1[1] + C2[0]) / 2                    # 552, centre of the DISPLAY | TOWER gutter
    gy = (TOP[1] + BOT[0]) / 2                  # 536, centre of the band gutter
    sx = DC_KEY[0]                              # 600, DC FILTER's left edge
    wy = DC_KEY[1] + DC_KEY[3] / 2              # 320, DC FILTER's centre line
    lx = LIFT[0] + LIFT[2] / 2                  # 120, above the Lift knob
    s.path(f"M{sx},{wy} L{gx},{wy} L{gx},{gy} L{lx + 5},{gy}", stroke=DIM, sw=1.2, dash="5 3")
    s.circle(sx, wy, 2.4, fill=DIM, stroke="none")
    mid_y, mid_x = (wy + gy) / 2, (gx + lx) / 2
    chevron(s, "flow.wire.down", gx, mid_y, direction="down", owner="flow.wire")
    chevron(s, "flow.wire.left", mid_x, gy, direction="left", owner="flow.wire")
    chevron(s, "flow.dc_lift", lx, gy, direction="down", owner="flow.wire")
    s.box("mark", "flow.wire", gx - 0.6, wy - 0.6, gx + 0.6, gy, panel="gutter")
    s.box("mark", "flow.wire", lx + 5, gy - 0.6, gx, gy + 0.6, panel="gutter")
    s.box("mark", "flow.wire.stub", TOWER[0] + 2, wy - 0.6, sx - 2.4, wy + 0.6, panel="tower")
    s.spec("flow.wire", lx, wy - 2.4, sx + 2.4 - lx, gy - wy + 2.4, kind="flow mark",
           path=[[sx, wy], [gx, wy], [gx, gy], [lx, gy]], port_dot_r=2.4, stroke="1.2 wide, dashed 5/3",
           chevrons=[[gx, mid_y, "down"], [mid_x, gy, "left"], [lx, gy, "down"]],
           note="signal wire: a port dot on DC FILTER's left edge, a stub out of the tower, down the "
                "DISPLAY|TOWER gutter and along the band gutter into LIFT; dashed with direction chevrons")
    return {"wire_mid": (mid_x, mid_y)}


def frame(s, w, h):
    s.rect(0, 0, w, h, fill=BG, stroke=EDGE, r=0)


def resize_grip(s, x, y, size):
    """Corner resizer (JUCE's corner component, drawn by LookAndFeel::drawCornerResizer): three short
    diagonal lines in the window's bottom-right margin, never over a panel."""
    s.cur = None
    for k in (0.3, 0.55, 0.8):
        s.line(x + size * (1 - k), y + size - 1.5, x + size - 1.5, y + size * (1 - k), stroke=DIM, sw=1)
    s.box("ctrl", "resize_grip", x, y, x + size, y + size, label="resize_grip", panel=None)
    s.spec("resize_grip", x, y, size, size, kind="corner resizer",
           note="hit area = this rect; drag resizes at the fixed aspect ratio; sits in the window margin")


def full():
    s = Svg(W, H, page_h=H + 92, min_pad=8)
    frame(s, W, H)
    header_full(s)
    geo = display_full(s)
    tower_full(s)
    geo["meters"] = meters_full(s)
    geo["bottom"] = bottom_full(s)
    resize_grip(s, W - 16, H - 16, 16)
    s.cur = None
    note(s, 16, H + 22, "Full view v4, base 1120 × 720. Grid: 8-unit steps, 16 margin, 16 gutters. Columns C1 16–544 "
                        "(display / Lift, Soft Clip: two 256 cards), C2 560–864 (tower: Gain > Limiter > Stereo), "
                        "C3 880–1104 (meters + Output / Punch).")
    note(s, 16, H + 40, "Bands: header 0–40, top 56–528, bottom 544–704. Module row: titles y 571, knobs y 610, "
                        "labels y 644, values y 658, footer 666–686 (text baseline 678.9). Character and meter "
                        "labels y 462 / values 476; Style and True Peak row 490–510.")
    note(s, 16, H + 58, "Knob tiers: Gain ring r 84 > Character r 40 > every module knob r 26. Signal path: dashed "
                        "wire Gain > DC Filter > Lift, chevrons Lift > Soft Clip > Limiter (bracket: Character, "
                        "Style, Stereo) > Punch > Output.")
    note(s, 16, H + 76, "Meters: GR (own 0 to −12 scale) | IN and OUT on ONE dBFS ruler (0 to −20, between them) | "
                        "Output fader. IN over readout above IN. History: dashed line under 0 = Output ceiling. "
                        "Blue = notes.")
    s.save("layout-full")
    s.save_rects("rects-full", {"view": "full", "size": [W, H], "units": "base units, rect = (x, y, w, h)",
                                "example": "Gain +6.40 dB, Output -1.00 dB, GR 3.4 dB, Punch off"})
    s.geo = geo
    return s


def spectrum():
    # the display panel with MULTIBAND expanded, cropped with an 8-unit margin
    s = Svg(W, H, page_w=DISPLAY[2] + 16, page_h=DISPLAY[3] + 16 + 72, origin=(DISPLAY[0] - 8, DISPLAY[1] - 8),
            min_pad=8)
    s.rect(DISPLAY[0] - 8, DISPLAY[1] - 8, DISPLAY[2] + 16, DISPLAY[3] + 16, fill=BG, stroke="none", r=0)
    geo = display_full(s, state="spectrum")
    s.cur = None
    by = DISPLAY[1] + DISPLAY[3] + 8
    note(s, 16, by + 16, "Display panel with MULTIBAND expanded (same rect 16, 56, 528, 472).", size=8.5)
    note(s, 16, by + 31, "History folds to its title row; Recovery and Peak Labels stay, drawn disabled.", size=8.5)
    note(s, 16, by + 46, "One dB scale below the cells (0 to −48): lids hang from 0 dB by each band's reduction,", size=8.5)
    note(s, 16, by + 61, "one dark fill between IN and OUT is what was taken away. Grid drawn above the fills.", size=8.5)
    s.save("layout-spectrum")
    s.save_rects("rects-spectrum", {"view": "full view, MULTIBAND expanded (display panel only)",
                                    "size": [W, H], "units": "window coordinates, rect = (x, y, w, h)"})
    s.geo = geo
    return s


# =============================================================================================
# COMPACT VIEW (780 x 256)
# =============================================================================================

# --- grid: 8 margin, 8 gutters; five columns. The module row runs in signal order --------------
CW, CH = 780, 256
CHEAD_H = 32
CTOP = (40, 148)           # top band
CBOT = (156, 248)          # bottom band (module row)
K1 = (8, 136)              # GAIN (+ DC Filter, Gain Match) / LIFT            128 wide
K2 = (144, 272)            # LOUDNESS / SOFT CLIP                             128 wide
K3 = (280, 464)            # LIMITER (Character + Style over Stereo), full height like the full-view tower
K4 = (472, 600)            # MULTIBAND band rows / PUNCH                      128 wide
K5 = (608, 772)            # METERS + OUTPUT, full height
CPAD = 8

# --- compact knob tiers ----------------------------------------------------------------------
CG_BODY, CG_RING = 19, 26              # Gain (same art as the full-view tier 3: ring 3 wide)
CC_BODY, CC_RING = 13, 18              # Character
CM_BODY, CM_RING = 10, 14              # modules and Stereo

# --- compact header --------------------------------------------------------------------------
CPRESET_PREV = (282, 6, 20, 20)
CPRESET_WIN = (306, 6, 168, 20)        # centred on x 390
CPRESET_NEXT = (478, 6, 20, 20)
CPRESET_SAVE = (502, 6, 20, 20)
CDELTA = (580, 6, 56, 20)
CVIEW_KEY = (644, 6, 20, 20)
CABOUT = (668, 6, 20, 20)
CBYPASS = (700, 6, 72, 20)

# --- compact top band: shared rows -----------------------------------------------------------
CT_CAP_BASE = 56                        # caption row
CT_KNOB = 80                            # Gain and Character centre line
CT_ROW_Y, CT_ROW_H = 124, 16            # DC/Gain Match, Auto Reset/Reset, Style
CT_KEY_BASE = CT_ROW_Y + CT_ROW_H / 2 + 7 * 0.36   # 134.52: key-row text baseline
CT_LINE = CT_KEY_BASE - 16              # 118.52: "LABEL value" line under both knobs, one band-row pitch up
CBAND_PITCH = 16                        # band rows: baselines 86.5 / 102.5 / 118.5 / 134.5 (HIGH = key row)
CSEL_SHORT, CSEL_LONG = 34, 52          # compact selector buttons

# --- compact bottom band ---------------------------------------------------------------------
CB_SW_Y = 164                           # power switch 22 x 12
CB_TITLE = 173
CB_KNOB = 195
CB_LINE = 218
CB_FOOT, CB_FOOT_H = 224, 16
CB_FOOT_BASE = CB_FOOT + CB_FOOT_H / 2 + 7 * 0.36   # 234.52
CGAIN = (K1[0], CTOP[0], K1[1] - K1[0], CTOP[1] - CTOP[0])
CLOUD = (K2[0], CTOP[0], K2[1] - K2[0], CTOP[1] - CTOP[0])
CBANDS = (K4[0], CTOP[0], K4[1] - K4[0], CTOP[1] - CTOP[0])
CLIFT = (K1[0], CBOT[0], K1[1] - K1[0], CBOT[1] - CBOT[0])
CCLIP = (K2[0], CBOT[0], K2[1] - K2[0], CBOT[1] - CBOT[0])
CPUNCH = (K4[0], CBOT[0], K4[1] - K4[0], CBOT[1] - CBOT[0])

# --- compact meters (608, 40, 164, 208): GR | IN . ruler . OUT | fader, as the full view ------
CSCALE_TOP, CSCALE_BOT = 56, 184        # every scale: 3 labelled rows 64 apart
COVER = 5                               # fader track runs 5 past each end of the scale
CGR_SCALE_X = 636                       # 0 / -6 / -12, right-aligned
CGR_TUBE = (640, 56, 14, 128)
CIN_BARS = (674, 680)                   # 4-wide bars, 2 apart; 20 right of GR
CIO_RULER_X = 696                       # shared IN/OUT ruler, labels centred (0 / -10 / -20)
COUT_BARS = (708, 714)
COVER_LAMP_Y, COVER_LAMP_H = 49, 4      # 3 above the tubes
CIN_OVER_BASE = 52                      # IN over readout, 7 high, level with the lamp
CFADER_X = 742
CFADER_CAP = (22, 10)
CMET_LABEL, CMET_VALUE = 206, 218
CTRUE_PEAK = (662, 224, 68, 16)         # on the module footer line, centred on the IN/OUT axis x 696


def compact():
    s = Svg(CW, CH, page_h=CH + 50, min_text=7, min_pad=6, gutter_tol=1)   # 8-unit gutters: marks keep 1 clear
    frame(s, CW, CH)
    geo = {}
    # header ---------------------------------------------------------------------------------
    s.rect(0, 0, CW, CHEAD_H, fill=PANEL, stroke="none", r=0)
    s.line(0, CHEAD_H, CW, CHEAD_H)
    s.panels["header"] = (0, 0, CW, CHEAD_H)
    s.cur = "header"
    s.spec("panel.header", 0, 0, CW, CHEAD_H, kind="panel")
    w = s.text(8, 21, "LUFSMAXX", size=13, weight=700, spacing=2, owner="wordmark")
    s.spec("wordmark", 8, 11, round(w), 10, kind="text", baseline=21, size=13)
    w = s.text(112, 21, "ANYMEANS", size=7, fill=DIM, weight=600, spacing=1.5, owner="brand")
    s.spec("brand", 112, 16, round(w), 5, kind="text", baseline=21, size=7)
    icon_key(s, "preset.prev", *CPRESET_PREV, "prev")
    x, y, pw, ph = CPRESET_WIN
    s.rect(x, y, pw, ph, fill=WELL, stroke=EDGE, r=4)
    s.box("ctrl", "preset.window", x, y, x + pw, y + ph)
    s.spec("preset.window", *CPRESET_WIN, kind="preset window",
           note="no category caption in the compact view (it is in the window's tooltip); click opens the menu")
    geo["preset"] = preset_parts(s, x, y, pw, ph, cat=None, name_x=x + 8, name_base=13.5, name_size=9.5, dot_r=2.4,
                                 dot_gap=6, dot_dy=10, div_inset=22, div_pad=4, chev=(15, 11, 7, 8, 12), chev_sw=1.4)
    icon_key(s, "preset.next", *CPRESET_NEXT, "next")
    icon_key(s, "preset.save", *CPRESET_SAVE, "save")
    key(s, "delta", *CDELTA, "DELTA", size=7.5)
    icon_key(s, "view.full", *CVIEW_KEY, "full", note="switches to the full view")
    icon_key(s, "about", *CABOUT, "gear", note="About and settings")
    bypass_key(s, "bypass", *CBYPASS, size=7.5)

    # K1 top: GAIN hero + DC Filter + Gain Match (the first stages, so the first column) ---------
    panel(s, "gain", *CGAIN, r=8)
    gcx = (K1[0] + K1[1]) / 2
    knob(s, "gain", gcx, CT_KNOB, CG_BODY, CG_RING, 0.32, sw=3, label="GAIN", value="+6.40 dB",
         oneline_y=CT_LINE, size=7.5, vsize=9, vreserve="+20.00 dB")
    key(s, "dc_filter", K1[0] + CPAD, CT_ROW_Y, 48, CT_ROW_H, "DC FILTER", size=7)
    key(s, "gain_match", K1[0] + CPAD + 48 + 4, CT_ROW_Y, 60, CT_ROW_H, "GAIN MATCH", size=7)

    # K2 top: loudness ---------------------------------------------------------------------------
    panel(s, "loudness", *CLOUD, r=8)
    lx0 = K2[0] + CPAD
    caption(s, lx0, CT_CAP_BASE, "INTEGRATED", size=7, owner="loud.integrated")
    vr = lx0 - 1 + tw("−00.0", 28, 300)
    s.text(vr, 90, "−14.2", size=28, weight=300, anchor="end", owner="loud.integrated", reserve="−00.0")
    ux = vr + 4
    uw = s.text(ux, 90, "LUFS", size=7.5, fill=DIM, weight=600, owner="loud.integrated")
    s.spec("loud.integrated", lx0, CT_CAP_BASE - 6, ux + uw - lx0, 90 - CT_CAP_BASE + 6, kind="readout",
           caption_baseline=CT_CAP_BASE, value_baseline=90, value_size=28, value_right=round(vr, 1),
           unit_x=round(ux, 1), widest="−00.0")
    stats = {}
    for i, (cap, val, nm) in enumerate((("S", "−13.8", "short_term"), ("M", "−12.9", "momentary"),
                                        ("TP", "−0.1", "true_peak_max"))):
        xx = lx0 + 38 * i
        cw_ = s.text(xx, 106, cap, size=7, fill=DIM, weight=700, owner="loud.stats")
        s.text(xx + cw_ + 3, 106, val, size=8, owner="loud.stats." + nm, reserve="−00.0")
        s.spec("loud." + nm, xx, 99, cw_ + 3 + tw("−00.0", 8), 8, kind="readout", baseline=106,
               value_x=round(xx + cw_ + 3, 1), widest="−00.0")
        stats[cap] = (xx, xx + cw_ + 3)
    geo["stats"] = stats
    key(s, "loud.auto_reset", lx0, CT_ROW_Y, 60, CT_ROW_H, "AUTO RESET", on=True, size=7)
    key(s, "loud.reset", lx0 + 64, CT_ROW_Y, 48, CT_ROW_H, "RESET", size=7)

    # K3: LIMITER panel over both bands (Character + Style, then Stereo) ------------------------
    panel(s, "limiter", K3[0], CTOP[0], K3[1] - K3[0], CBOT[1] - CTOP[0], r=8)
    lcx = (K3[0] + K3[1]) / 2
    title(s, "limiter.title", K3[0] + CPAD, CT_CAP_BASE, "LIMITER", size=7.5)
    knob(s, "character", lcx, CT_KNOB, CC_BODY, CC_RING, 0.2, sw=2.5, label="CHARACTER", value="2.00",
         oneline_y=CT_LINE, size=7, vsize=8.5, vreserve="10.00")
    caption(s, lcx - CC_RING - 5, CT_KNOB + 15, "LOUD", size=7, anchor="end", spacing=0.3, owner="character.ends")
    caption(s, lcx + CC_RING + 5, CT_KNOB + 15, "SMOOTH", size=7, spacing=0.3, owner="character.ends")
    segmented(s, "style", CT_ROW_Y, (CSEL_SHORT, CSEL_LONG, CSEL_SHORT, CSEL_SHORT), CT_ROW_H,
              ("OPEN", "BALANCED", "TIGHT", "HARD"), 1, size=7, centre=lcx,
              note="no caption in the compact view (each button keeps its tooltip); centred on the Character axis")
    s.line(K3[0] + CPAD, 152, K3[1] - CPAD, 152, stroke=RULE, dash="4 3")
    title(s, "stereo.title", K3[0] + CPAD, CB_TITLE, "STEREO", size=7.5)
    tx, sx = lcx - 44, lcx + 44
    knob(s, "stereo.transient", tx, CB_KNOB, CM_BODY, CM_RING, 0.2, sw=2.5, label="TRANSIENT", value="20 %",
         oneline_y=CB_LINE, size=7, vsize=8, vreserve="100 %")
    knob(s, "stereo.sustain", sx, CB_KNOB, CM_BODY, CM_RING, 0.4, sw=2.5, label="SUSTAIN", value="40 %",
         oneline_y=CB_LINE, size=7, vsize=8, vreserve="100 %")
    lw_, lx_ = 40, lcx - 20
    s.path(f"M{tx},{CB_LINE + 3} L{tx},{CB_FOOT + 8} L{lx_ - 3},{CB_FOOT + 8}", stroke=DIM, sw=1)
    s.path(f"M{sx},{CB_LINE + 3} L{sx},{CB_FOOT + 8} L{lx_ + lw_ + 3},{CB_FOOT + 8}", stroke=DIM, sw=1)
    key(s, "stereo.link", lx_, CB_FOOT, lw_, CB_FOOT_H, "LINK", on=True, size=7)
    geo["limiter_axis"] = lcx

    # K4 top: per-band reduction rows -------------------------------------------------------------
    panel(s, "bands", *CBANDS, r=8)
    bx0, bx1 = K4[0] + CPAD, K4[1] - CPAD
    title(s, "bands.title", bx0, CT_CAP_BASE, "MULTIBAND", size=7.5)
    barx, barw = bx0 + 40, 40
    # scale header one row-pitch above the LOW row: the bar's ends and the values' unit
    hb = CT_KEY_BASE - 4 * CBAND_PITCH
    s.text(barx, hb, "0", size=7, fill=DIM, owner="bands.header")
    s.text(barx + barw, hb, "−12", size=7, fill=DIM, anchor="end", owner="bands.header")
    s.text(bx1, hb, "dB", size=7, fill=DIM, weight=600, anchor="end", owner="bands.header")
    s.spec("bands.header", bx0, hb - 5, bx1 - bx0, 5, kind="scale captions", baseline=round(hb, 2),
           note="'0' left-aligned on the bar start, '−12' right-aligned on the bar end, 'dB' right-aligned over the "
                "values; 7 high, regular (dB semibold)")
    rows = []
    for i, (nm, r) in enumerate(zip(BANDS, BAND_RED)):
        base = CT_KEY_BASE - (3 - i) * CBAND_PITCH
        s.text(bx0, base, nm, size=7, fill=DIM, weight=700, owner="bands." + nm)
        by = round(base - 7)
        s.rect(barx, by, barw, 7, fill=WELL, stroke=EDGE, r=2)
        s.rect(barx + 1, by + 1, (barw - 2) * r / 12, 5, fill=DARK, stroke="none", r=1)
        s.box("ctrl", "bands." + nm, barx, by, barx + barw, by + 7)
        s.text(bx1, base, f"−{r:.1f}", size=8.5, anchor="end", weight=600, owner="bands." + nm,
               reserve="−00.0")
        s.spec(f"bands.{nm.lower().replace(' ', '_')}", bx0, base - 8, bx1 - bx0, 10, kind="band row",
               bar=[barx, by, barw, 7], baseline=round(base, 2),
               note="name (7, bold), 0..12 dB bar filling from the left, value right-aligned (8.5, widest '−00.0')")
        rows.append(round(base, 2))
    geo["bands"] = (bx0, barx, barw, bx1, rows, round(hb, 2))

    # bottom band: Lift > Soft Clip > (Stereo, in the limiter) > Punch -------------------------
    def cmodule(name, rect, ttl, on=True):
        panel(s, name, *rect, r=8)
        power(s, name + ".on", rect[0] + CPAD, CB_SW_Y, on=on, w=22, h=12)
        title(s, name + ".title", rect[0] + CPAD + 22 + 6, CB_TITLE, ttl, size=7.5)

    cmodule("lift", CLIFT, "LIFT")
    cx = CLIFT[0] + CLIFT[2] / 2
    knob(s, "lift.amount", cx, CB_KNOB, CM_BODY, CM_RING, 0.3, sw=2.5, label="AMOUNT", value="+3.0 dB",
         oneline_y=CB_LINE, size=7, vsize=8, vreserve="+10.0 dB")
    activity_meter(s, "lift.meter", cx, CB_FOOT_BASE, "LIFTING", "+2.4", 0.24, 26, size=7, h=5, reserve="+10.0")
    cmodule("clip", CCLIP, "SOFT CLIP")
    cx = CCLIP[0] + CCLIP[2] / 2
    knob(s, "clip.mix", cx, CB_KNOB, CM_BODY, CM_RING, 0.5, sw=2.5, label="MIX", value="50 %",
         oneline_y=CB_LINE, size=7, vsize=8, vreserve="100 %")
    segmented(s, "clip.shape", CB_FOOT, (CSEL_SHORT,) * 3, CB_FOOT_H, ("LOW", "MID", "HIGH"), 1, size=7,
              centre=cx, note="no caption in the compact view (each button keeps its tooltip); centred on the "
                              "Mix axis")
    cmodule("punch", CPUNCH, "PUNCH", on=False)
    cx = CPUNCH[0] + CPUNCH[2] / 2
    knob(s, "punch.amount", cx, CB_KNOB, CM_BODY, CM_RING, 0.2, sw=2.5, label="AMOUNT", value="40 %",
         oneline_y=CB_LINE, size=7, vsize=8, dim=True, vreserve="200 %")
    activity_meter(s, "punch.catch", cx, CB_FOOT_BASE, "CATCH", "0.0", 0.0, 28, size=7, h=5, scale="0..6 dB (the bar "
                   "stops at 6; the number does not)", reserve="−00.0", dim=True)

    # K5: meters + output, full height (GR | IN . ruler . OUT | fader, as the full view) -------------
    panel(s, "meters", K5[0], CTOP[0], K5[1] - K5[0], CBOT[1] - CTOP[0], r=8)
    odb = OUTPUT_DEFAULT

    def clabel(xx, lab):
        s.text(xx, CMET_LABEL, lab, size=7, fill=DIM, anchor="middle", weight=700, owner="meters.label." + lab.lower())
        s.spec("meters.label." + lab.lower(), xx - tw(lab, 7, 700) / 2, CMET_LABEL - 5, tw(lab, 7, 700), 5,
               kind="caption", centre_x=xx, baseline=CMET_LABEL, size=7)

    mg = meters_block(s, {
        "top": CSCALE_TOP, "bot": CSCALE_BOT, "rows": 3, "scale_size": 7, "scale_dy": 2.5,
        "gr_tube": (CGR_TUBE[0], CGR_TUBE[2]), "gr_segments": 12, "gr_scale_x": CGR_SCALE_X,
        "gr_labels": ("0", "−6", "−12"), "bar_w": 4, "bar_gap": 2,
        "in_x": CIN_BARS[0], "out_x": COUT_BARS[0], "ruler_x": CIO_RULER_X, "io_labels": (0, -10, -20),
        "in_over_base": CIN_OVER_BASE, "lamp_y": COVER_LAMP_Y, "lamp_h": COVER_LAMP_H,
        "fader_x": CFADER_X, "cap": CFADER_CAP, "over": COVER, "track_w": 3, "ceil_out": 1, "label": clabel},
        odb)
    gx = mg["gr_x"]
    s.text(gx, CMET_VALUE, f"−{GR_DB:.1f}", size=8.5, anchor="middle", weight=600, owner="meter.gr.value",
           reserve="−00.0")
    value_spec(s, "meter.gr.value", gx, CMET_VALUE, f"−{GR_DB:.1f}", 8.5, 600, reserve="−00.0",
               note="readout, not typeable")
    s.text(CFADER_X, CMET_VALUE, f"−{-odb:.2f}", size=8.5, anchor="middle", owner="output.value", reserve="−20.00")
    value_spec(s, "output.value", CFADER_X, CMET_VALUE, f"−{-odb:.2f}", 8.5, reserve="−20.00")
    s.items["output.fader"]["drawn"] = "at the default -0.10 dB: the worst case for the ceiling line"
    key(s, "truepeak", *CTRUE_PEAK, "TRUE PEAK", on=True, size=7)
    geo["meters"] = mg

    # flow marks: Gain down into Lift, then left to right along the module row into the meters
    s.cur = None
    chevron(s, "flow.gain_lift", gcx, (CTOP[1] + CBOT[0]) / 2, direction="down", size=3.0)
    for nm, xx in (("flow.lift_clip", (K1[1] + K2[0]) / 2), ("flow.clip_limiter", (K2[1] + K3[0]) / 2),
                   ("flow.limiter_punch", (K3[1] + K4[0]) / 2), ("flow.punch_output", (K4[1] + K5[0]) / 2)):
        chevron(s, nm, xx, CB_TITLE - 3, size=3.0)

    resize_grip(s, CW - 8, CH - 8, 8)
    s.cur = None
    note(s, 8, CH + 18, "Compact view v4, base 780 × 256. Columns: 8–136 Gain / Lift · 144–272 loudness / Soft Clip "
                        "· 280–464 Limiter / Stereo · 472–600 bands / Punch · 608–772 meters. Module row in signal "
                        "order.", size=8)
    note(s, 8, CH + 34, "Every parameter and on/off stays reachable. Keys show state by fill (no lamps); selector "
                        "rows have no caption. Output at its default −0.10 dB. Blue = notes.", size=8)
    s.save("layout-compact")
    s.save_rects("rects-compact", {"view": "compact", "size": [CW, CH], "units": "base units, rect = (x, y, w, h)",
                                   "example": "Gain +6.40 dB, Output -0.10 dB (default), GR 3.4 dB, Punch off"})
    s.geo = geo
    return s


if __name__ == "__main__":
    total = 0
    total += full().report("full")
    total += spectrum().report("spectrum")
    total += compact().report("compact")
    print("wrote", HERE, "| issues:", total)
