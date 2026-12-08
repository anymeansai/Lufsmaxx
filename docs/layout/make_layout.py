#!/usr/bin/env python3
"""Draws the LufsMaxx layout wireframes (grey boxes, no skin).

Run:  python3 docs/layout/make_layout.py
Writes layout-full.svg, layout-compact.svg, layout-spectrum.svg next to this file,
and a PNG of each at 2x when rsvg-convert is installed.

Every rectangle here is the same as in docs/UI-LAYOUT.md. Change both together.
"""

import math
import os
import shutil
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))

# Wireframe greys
BG = "#ececec"
PANEL = "#dcdcdc"
WELL = "#c4c4c4"
EDGE = "#8a8a8a"
CTRL = "#f7f7f7"
DARK = "#555555"
INK = "#222222"
DIM = "#6b6b6b"
NOTE = "#1f5fbf"   # annotation colour (sizes, notes); not part of the design
FONT = "Inter, DejaVu Sans, sans-serif"


class Svg:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.parts = []

    def add(self, s):
        self.parts.append(s)

    def rect(self, x, y, w, h, fill=CTRL, stroke=EDGE, r=4, sw=1, dash=None, opacity=1):
        d = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{fill}" '
                 f'stroke="{stroke}" stroke-width="{sw}" opacity="{opacity}"{d}/>')

    def line(self, x1, y1, x2, y2, stroke=EDGE, sw=1, dash=None):
        d = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{stroke}" stroke-width="{sw}"{d}/>')

    def text(self, x, y, s, size=10, fill=INK, anchor="start", weight=400, spacing=0):
        s = s.replace("&", "&amp;").replace("<", "&lt;")
        ls = f' letter-spacing="{spacing}"' if spacing else ""
        self.add(f'<text x="{x}" y="{y}" font-family="{FONT}" font-size="{size}" fill="{fill}" '
                 f'text-anchor="{anchor}" font-weight="{weight}"{ls}>{s}</text>')

    def circle(self, cx, cy, r, fill=CTRL, stroke=EDGE, sw=1, dash=None):
        d = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"{d}/>')

    def path(self, d, fill="none", stroke=EDGE, sw=1, opacity=1, dash=None):
        da = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<path d="{d}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}" opacity="{opacity}"{da}/>')

    def save(self, name):
        body = "\n".join(self.parts)
        svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{self.w}" height="{self.h}" '
               f'viewBox="0 0 {self.w} {self.h}">\n<rect width="100%" height="100%" fill="{BG}"/>\n'
               f'{body}\n</svg>\n')
        path = os.path.join(HERE, name + ".svg")
        with open(path, "w") as f:
            f.write(svg)
        if shutil.which("rsvg-convert"):
            subprocess.run(["rsvg-convert", "-z", "2", "-o", os.path.join(HERE, name + ".png"), path], check=True)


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
    return f"M{x0:.1f},{y0:.1f} A{r},{r} 0 {large} 1 {x1:.1f},{y1:.1f}"


def knob(s, cx, cy, body, ring, frac, label=None, value=None, label_dy=None, size=9, note=None):
    """A knob: value ring (track + value arc) round a body with a pointer."""
    s.path(arc(cx, cy, ring, -135, 135), stroke=WELL, sw=3)
    s.path(arc(cx, cy, ring, -135, -135 + 270 * frac), stroke=DARK, sw=3)
    s.circle(cx, cy, body, fill=CTRL, stroke=EDGE, sw=1.2)
    a = math.radians(-135 + 270 * frac)
    s.line(cx + body * 0.35 * math.sin(a), cy - body * 0.35 * math.cos(a),
           cx + body * 0.85 * math.sin(a), cy - body * 0.85 * math.cos(a), stroke=INK, sw=2)
    dy = label_dy if label_dy is not None else ring + 16
    if label:
        s.text(cx, cy + dy, label, size=size, fill=DIM, anchor="middle", weight=600, spacing=1)
    if value:
        s.text(cx, cy + dy + size + 6, value, size=size + 1, anchor="middle")
    if note:
        s.text(cx + ring + 4, cy - ring + 2, note, size=7.5, fill=NOTE)


def key(s, x, y, w, h, label, on=False, size=8.5, led=False):
    s.rect(x, y, w, h, fill=DARK if on else CTRL, stroke=EDGE, r=4)
    tx = x + w / 2
    if led:
        s.circle(x + 9, y + h / 2, 2.6, fill=INK if on else WELL, stroke="none")
        tx += 5
    s.text(tx, y + h / 2 + size * 0.36, label, size=size, fill=CTRL if on else INK, anchor="middle", weight=600)


def power(s, x, y, on=True, w=26, h=14):
    s.rect(x, y, w, h, fill=WELL, stroke=EDGE, r=h / 2)
    cx = x + w - h / 2 if on else x + h / 2
    s.circle(cx, y + h / 2, h / 2 - 2, fill=DARK if on else CTRL, stroke=EDGE)


def toggle(s, x, y, w, h, on=True):
    s.rect(x, y, w, h, fill=WELL, stroke=EDGE, r=h / 2)
    cx = x + w - h / 2 if on else x + h / 2
    s.circle(cx, y + h / 2, h / 2 - 3, fill=DARK if on else CTRL, stroke=EDGE)


def tube(s, x, y, w, h, frac, from_top=False, segments=0):
    s.rect(x, y, w, h, fill=WELL, stroke=EDGE, r=2)
    if segments:
        gap = 2
        seg = (h - gap * (segments + 1)) / segments
        lit = round(segments * frac)
        for i in range(segments):
            sy = y + gap + i * (seg + gap)
            on = i < lit if from_top else i >= segments - lit
            s.rect(x + 2, sy, w - 4, seg, fill=DARK if on else CTRL, stroke="none", r=1)
    else:
        fh = h * frac
        fy = y if from_top else y + h - fh
        s.rect(x + 1, fy, w - 2, fh, fill=DARK, stroke="none", r=1)


def chevron(s, x, y):
    s.path(f"M{x - 3},{y - 5} L{x + 2},{y} L{x - 3},{y + 5}", stroke=DIM, sw=1.5)


def dim_note(s, x, y, text):
    s.text(x, y, text, size=7.5, fill=NOTE)


# ---------------------------------------------------------------------------------------------
# History graph (two-slope scale: 0 to -12 dB top half, -12 to -36 dB bottom half)


def history_y(db, top, bottom):
    mid = (top + bottom) / 2
    if db >= -12:
        return top + (-db / 12.0) * (mid - top)
    return mid + ((-db - 12) / 24.0) * (bottom - mid)


def history(s, x0, x1, top, bottom, gutter_x, label_size=8, peak_labels=True, compact=False):
    for db in (0, -3, -6, -9, -12, -18, -24, -30):
        y = history_y(db, top, bottom)
        s.line(x0, y, x1, y, stroke="#a9a9a9" if db not in (0, -12) else "#8f8f8f", sw=1,
               dash=None if db in (0, -12) else "3 3")
        if db:
            s.text(gutter_x, y + 3, "−" + str(-db), size=label_size, fill=DIM, anchor="end")
    # output area (fake signal) and reduction line from the top
    n = 120
    pts_out, pts_red = [], []
    for i in range(n + 1):
        t = i / n
        x = x0 + t * (x1 - x0)
        lvl = -6 - 4 * math.sin(t * 13) * math.sin(t * 3.1) - 2 * math.sin(t * 41)
        red = max(0.0, 3.2 + 2.6 * math.sin(t * 17) * math.sin(t * 2.3) + 1.6 * math.sin(t * 53))
        pts_out.append((x, history_y(max(-36, min(0, lvl)), top, bottom)))
        pts_red.append((x, history_y(-red, top, bottom)))
    d = f"M{x0},{bottom} " + " ".join(f"L{x:.1f},{y:.1f}" for x, y in pts_out) + f" L{x1},{bottom} Z"
    s.path(d, fill="#b5b5b5", stroke="none", opacity=0.9)
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pts_out), stroke="#7a7a7a", sw=1)
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pts_red), stroke=INK, sw=1.6)
    if peak_labels:
        # deepest (filled) and lightest (outlined) reduction peaks
        picks = [(0.22, "−5.6", True), (0.47, "−1.9", False), (0.71, "−7.4", True)]
        for t, txt, filled in picks:
            i = int(t * n)
            j = max(range(max(0, i - 6), min(n, i + 6)), key=lambda k: -pts_red[k][1] if not filled else pts_red[k][1])
            px, py = pts_red[j]
            s.circle(px, py, 2, fill=INK, stroke="none")
            s.line(px, py, px, py + 9, stroke=INK)
            w = 26 if compact else 30
            s.rect(px - w / 2, py + 9, w, 13, fill=INK if filled else CTRL, stroke=INK, r=3)
            s.text(px, py + 18.5, txt, size=8, fill=CTRL if filled else INK, anchor="middle", weight=600)


# ---------------------------------------------------------------------------------------------
# Full view: 1000 x 680


def full():
    s = Svg(1000, 680)

    # Header 0..52
    s.rect(0, 0, 1000, 52, fill=PANEL, stroke="none", r=0)
    s.line(0, 52, 1000, 52)
    s.text(24, 33, "LUFSMAXX", size=19, weight=700, spacing=3)
    key(s, 339, 12, 28, 28, "‹", size=14)
    s.rect(371, 12, 224, 28, fill=WELL, stroke=EDGE, r=5)
    s.text(383, 30, "LOUD", size=7.5, fill=DIM, weight=600, spacing=1)
    s.text(415, 30.5, "Club Master", size=11.5)
    s.circle(489, 26, 3, fill=INK, stroke="none")
    s.text(583, 30, "▾", size=11, anchor="end", fill=DIM)
    key(s, 599, 12, 28, 28, "›", size=14)
    key(s, 633, 12, 28, 28, "SAVE", size=6.5)
    s.text(704, 31, "ANYMEANS", size=8.5, fill=DIM, weight=600, spacing=2)
    key(s, 776, 12, 64, 28, "DELTA", led=True)
    key(s, 848, 12, 28, 28, "⇲", size=12)
    key(s, 882, 12, 28, 28, "i", size=11)
    s.rect(928, 10, 48, 32, fill=CTRL, stroke=EDGE, r=16)
    s.text(952, 31, "⏻", size=14, anchor="middle")
    dim_note(s, 928, 50, "BYPASS")

    # Display panel (16, 64, 588, 428)
    s.rect(16, 64, 588, 428, fill=PANEL, stroke=EDGE, r=10)
    s.text(36, 94, "INTEGRATED", size=8.5, fill=DIM, weight=600, spacing=1.5)
    s.text(34, 142, "−9.2", size=46, weight=300)
    s.text(140, 142, "LUFS", size=11, fill=DIM, weight=600, spacing=1)
    # view tabs
    s.rect(424, 80, 164, 26, fill=WELL, stroke=EDGE, r=6)
    s.rect(426, 82, 80, 22, fill=CTRL, stroke=EDGE, r=5)
    s.text(466, 96.5, "HISTORY", size=8.5, anchor="middle", weight=600)
    s.text(547, 96.5, "SPECTRUM", size=8.5, anchor="middle", fill=DIM, weight=600)
    key(s, 424, 114, 96, 24, "AUTO RESET", on=True, led=True)
    key(s, 526, 114, 62, 24, "↺ RESET")
    # graph well
    s.rect(36, 158, 552, 238, fill=WELL, stroke=EDGE, r=6)
    history(s, 64, 546, 168, 386, 60)
    # band bars (always visible in History)
    for i, frac in enumerate((0.45, 0.25, 0.3, 0.15)):
        tube(s, 556 + i * 7.5, 176, 6, 196, frac, from_top=True)
    s.text(570, 388, "BANDS", size=6, fill=DIM, anchor="middle", weight=600)
    dim_note(s, 470, 405, "band reduction bars")
    # stats row
    for x, cap, val, unit in ((36, "SHORT-TERM", "−8.7", "LUFS"), (148, "MOMENTARY", "−7.9", "LUFS"),
                              (260, "TRUE PEAK MAX", "−1.0", "dBTP")):
        s.text(x, 424, cap, size=8, fill=DIM, weight=600, spacing=1.2)
        s.text(x, 454, val, size=21, weight=400)
        s.text(x + 52, 454, unit, size=8, fill=DIM)
    s.text(396, 424, "RECOVERY", size=8, fill=DIM, weight=600, spacing=1.2)
    s.rect(396, 442, 80, 6, fill=WELL, stroke=EDGE, r=3)
    s.circle(424, 445, 4, fill=DARK, stroke="none")
    s.text(396, 462, "fast", size=7, fill=DIM)
    s.text(476, 462, "slow", size=7, fill=DIM, anchor="end")
    key(s, 490, 428, 98, 24, "PEAK LABELS", on=True, led=True)

    # Hero panel (620, 64, 364, 428)
    s.rect(620, 64, 364, 428, fill=PANEL, stroke=EDGE, r=10)
    # big gain knob with scale
    cx, cy = 752, 186
    for i in range(21):
        a = math.radians(-135 + 270 * i / 20)
        r0, r1 = (99, 106) if i % 5 == 0 else (100, 103)
        s.line(cx + r0 * math.sin(a), cy - r0 * math.cos(a), cx + r1 * math.sin(a), cy - r1 * math.cos(a), stroke=DIM)
    for v in (0, 5, 10, 15, 20):
        a = math.radians(-135 + 270 * v / 20)
        s.text(cx + 116 * math.sin(a), cy - 116 * math.cos(a) + 3, str(v), size=8, fill=DIM, anchor="middle")
    knob(s, cx, cy, 64, 92, 0.32, label="GAIN", value="+6.40 dB", label_dy=116, size=11)
    key(s, 706, 330, 92, 22, "GAIN MATCH", led=True)
    s.line(636, 370, 968, 370, stroke="#b9b9b9")
    # meters
    tube(s, 886, 86, 6, 244, 0.72)
    tube(s, 895, 86, 6, 244, 0.70)
    tube(s, 908, 86, 24, 244, 0.28, from_top=True, segments=16)
    tube(s, 945, 86, 6, 244, 0.66)
    tube(s, 954, 86, 6, 244, 0.65)
    s.text(894, 348, "IN", size=8, fill=DIM, anchor="middle", weight=600)
    s.text(920, 348, "GR", size=8, fill=DIM, anchor="middle", weight=600)
    s.text(953, 348, "OUT", size=8, fill=DIM, anchor="middle", weight=600)
    s.text(920, 364, "−3.4", size=9.5, anchor="middle")
    # small row
    knob(s, 670, 412, 22, 28, 0.995, label="OUTPUT", value="−0.10 dB")
    knob(s, 770, 412, 22, 28, 0.2, label="CHARACTER", value="2.00")
    toggle(s, 846, 401, 44, 22, on=True)
    s.text(868, 460, "TRUE PEAK", size=9, fill=DIM, anchor="middle", weight=600, spacing=1)
    s.text(868, 475, "ON", size=10, anchor="middle")
    toggle(s, 922, 401, 44, 22, on=False)
    s.text(944, 460, "DC FILTER", size=9, fill=DIM, anchor="middle", weight=600, spacing=1)
    s.text(944, 475, "OFF", size=10, anchor="middle")

    # Signal-chain rack (16, 504, 968, 160)
    s.rect(16, 504, 968, 160, fill=PANEL, stroke=EDGE, r=10)
    for x in (204, 452, 808):
        s.line(x, 516, x, 652, stroke="#b9b9b9")
        chevron(s, x, 526)
    # LIFT 28..198
    power(s, 40, 518)
    s.text(74, 530, "LIFT", size=10, weight=700, spacing=1.5)
    knob(s, 100, 582, 22, 28, 0.3, label="AMOUNT", value="+3.0 dB", label_dy=46)
    tube(s, 150, 556, 6, 54, 0.4)
    s.text(153, 628, "LIFTING", size=7, fill=DIM, anchor="middle")
    # SOFT CLIP 210..446
    power(s, 222, 518)
    s.text(256, 530, "SOFT CLIP", size=10, weight=700, spacing=1.5)
    knob(s, 284, 582, 22, 28, 0.5, label="MIX", value="50 %", label_dy=46)
    s.text(380, 548, "SHAPE", size=7.5, fill=DIM, anchor="middle", weight=600, spacing=1)
    for i, name in enumerate(("LOW", "MID", "HIGH")):
        key(s, 336, 556 + i * 26, 88, 22, name, on=(i == 1))
    # LIMITER 458..802
    s.text(470, 530, "LIMITER", size=10, weight=700, spacing=1.5)
    s.text(526, 548, "STYLE", size=7.5, fill=DIM, anchor="middle", weight=600, spacing=1)
    for i, name in enumerate(("OPEN", "BALANCED", "TIGHT", "HARD")):
        key(s, 478, 556 + i * 24, 96, 21, name, on=(i == 1))
    s.line(592, 548, 592, 650, stroke="#b9b9b9")
    s.text(700, 548, "STEREO", size=7.5, fill=DIM, anchor="middle", weight=600, spacing=1)
    knob(s, 650, 588, 18, 24, 0.0, label="TRANSIENT", value="0 %", label_dy=42)
    knob(s, 750, 588, 18, 24, 0.0, label="SUSTAIN", value="0 %", label_dy=42)
    key(s, 689, 578, 22, 20, "∞", on=True, size=11)
    # PUNCH 814..972
    power(s, 826, 518, on=False)
    s.text(860, 530, "PUNCH", size=10, weight=700, spacing=1.5)
    knob(s, 893, 582, 22, 28, 0.0, label="AMOUNT", value="0 %", label_dy=46)

    # region notes
    dim_note(s, 20, 676, "Full view, base 1000 × 680 units. Display (16,64,588,428) · Hero (620,64,364,428) · "
                         "Signal chain (16,504,968,160). Blue text = notes, not design.")
    s.save("layout-full")


# ---------------------------------------------------------------------------------------------
# Spectrum tab (display panel only)


def spectrum():
    s = Svg(620, 456)
    ox, oy = -16 + 16, -64 + 8   # draw the display panel at (16, 8)

    def X(x):
        return x + ox

    def Y(y):
        return y + oy

    s.rect(X(16), Y(64), 588, 428, fill=PANEL, stroke=EDGE, r=10)
    s.text(X(36), Y(94), "INTEGRATED", size=8.5, fill=DIM, weight=600, spacing=1.5)
    s.text(X(34), Y(142), "−9.2", size=46, weight=300)
    s.text(X(140), Y(142), "LUFS", size=11, fill=DIM, weight=600, spacing=1)
    s.rect(X(424), Y(80), 164, 26, fill=WELL, stroke=EDGE, r=6)
    s.rect(X(506), Y(82), 80, 22, fill=CTRL, stroke=EDGE, r=5)
    s.text(X(466), Y(96.5), "HISTORY", size=8.5, anchor="middle", fill=DIM, weight=600)
    s.text(X(546), Y(96.5), "SPECTRUM", size=8.5, anchor="middle", weight=600)
    key(s, X(424), Y(114), 96, 24, "AUTO RESET", on=True, led=True)
    key(s, X(526), Y(114), 62, 24, "↺ RESET")
    s.rect(X(36), Y(158), 552, 238, fill=WELL, stroke=EDGE, r=6)

    px0, px1, top, bottom = X(42), X(582), Y(184), Y(372)

    def fx(f):
        return px0 + (math.log10(f) - math.log10(20)) / 3.0 * (px1 - px0)

    xover = (121, 1375, 6814)
    edges = [20] + list(xover) + [20000]
    names = ("LOW", "LOW MID", "HIGH MID", "HIGH")
    red = (4.2, 2.1, 2.9, 1.3)
    # band strip
    for i in range(4):
        a, b = fx(edges[i]), fx(edges[i + 1])
        s.rect(a + 1, Y(164), b - a - 2, 15, fill=CTRL, stroke=EDGE, r=3)
        s.text((a + b) / 2, Y(174.5), names[i], size=7, anchor="middle", weight=600, spacing=1)
        lid = red[i] / 12 * 56
        s.rect(a + 1, Y(180), b - a - 2, lid, fill="#a0a0a0", stroke="none", r=0, opacity=0.6)
        s.line(a + 1, Y(180) + lid, b - 1, Y(180) + lid, stroke=INK, sw=2)
        s.rect((a + b) / 2 - 15, Y(180) + lid + 3, 30, 13, fill=CTRL, stroke="none", r=3)
        s.text((a + b) / 2, Y(180) + lid + 12.5, f"−{red[i]:.1f}", size=8.5, anchor="middle", weight=600)
    for f in xover:
        s.line(fx(f), Y(180), fx(f), bottom, stroke=DIM, dash="3 3")
    for f, lab in ((50, "50"), (100, "100"), (200, "200"), (500, "500"), (1000, "1k"), (2000, "2k"),
                   (5000, "5k"), (10000, "10k")):
        s.line(fx(f), bottom, fx(f), bottom + 3, stroke=DIM)
        s.text(fx(f), bottom + 13, lab, size=7.5, fill=DIM, anchor="middle")
    # input (dashed) and output (filled) spectra
    pin, pout = [], []
    n = 160
    for i in range(n + 1):
        t = i / n
        f = 20 * 10 ** (3 * t)
        base = 0.42 + 0.08 * math.sin(t * 9) + 0.05 * math.sin(t * 31)
        band = 0 if f < xover[0] else 1 if f < xover[1] else 2 if f < xover[2] else 3
        yin = top + (bottom - top) * base
        yout = yin + red[band] * 4.2
        x = px0 + t * (px1 - px0)
        pin.append((x, yin))
        pout.append((x, yout))
    area = f"M{px0},{bottom} " + " ".join(f"L{x:.1f},{y:.1f}" for x, y in pout) + f" L{px1},{bottom} Z"
    s.path(area, fill="#b8b8b8", stroke="none", opacity=0.9)
    between = "M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pin) + " " + \
              " ".join(f"L{x:.1f},{y:.1f}" for x, y in reversed(pout)) + " Z"
    s.path(between, fill="#6f6f6f", stroke="none", opacity=0.55)
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pout), stroke=INK, sw=1.3)
    s.path("M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pin), stroke=DARK, sw=0.9, dash="4 3")
    for x, cap, val, unit in ((36, "SHORT-TERM", "−8.7", "LUFS"), (148, "MOMENTARY", "−7.9", "LUFS"),
                              (260, "TRUE PEAK MAX", "−1.0", "dBTP")):
        s.text(X(x), Y(424), cap, size=8, fill=DIM, weight=600, spacing=1.2)
        s.text(X(x), Y(454), val, size=21)
        s.text(X(x + 52), Y(454), unit, size=8, fill=DIM)
    dim_note(s, X(396), Y(430), "dark fill = what each band took away")
    dim_note(s, X(396), Y(444), "dashed = input, line = output")
    dim_note(s, X(20), 451, "Display panel, SPECTRUM tab (same rect as History).")
    s.save("layout-spectrum")


# ---------------------------------------------------------------------------------------------
# Compact view: 720 x 236


def compact():
    s = Svg(720, 250)
    # Header 0..32
    s.rect(0, 0, 720, 32, fill=PANEL, stroke="none", r=0)
    s.line(0, 32, 720, 32)
    s.text(12, 21, "LUFSMAXX", size=13, weight=700, spacing=2)
    key(s, 220, 6, 20, 20, "‹", size=11)
    s.rect(244, 6, 180, 20, fill=WELL, stroke=EDGE, r=4)
    s.text(254, 19.5, "Club Master", size=9.5)
    s.circle(318, 16, 2.4, fill=INK, stroke="none")
    s.text(416, 19.5, "▾", size=9, anchor="end", fill=DIM)
    key(s, 428, 6, 20, 20, "›", size=11)
    key(s, 452, 6, 20, 20, "S", size=7.5)
    key(s, 540, 6, 52, 20, "DELTA", size=7, led=True)
    key(s, 598, 6, 20, 20, "⇱", size=10)
    s.rect(626, 5, 82, 22, fill=CTRL, stroke=EDGE, r=11)
    s.text(667, 20, "⏻ BYPASS", size=8, anchor="middle", weight=600)

    # Row 1 (8, 38, 704, 100)
    s.rect(8, 38, 704, 100, fill=PANEL, stroke=EDGE, r=8)
    s.text(20, 55, "INTEGRATED", size=7, fill=DIM, weight=600, spacing=1)
    s.text(18, 86, "−9.2", size=27, weight=300)
    s.text(82, 86, "LUFS", size=8, fill=DIM, weight=600)
    s.text(20, 103, "S −8.7   M −7.9   TP −1.0", size=8.5, fill=INK)
    key(s, 20, 112, 72, 18, "AUTO RESET", on=True, size=6.5, led=True)
    key(s, 96, 112, 46, 18, "RESET", size=6.5)
    s.line(182, 46, 182, 130, stroke="#b9b9b9")
    knob(s, 232, 80, 24, 32, 0.32, label=None)
    s.text(232, 128, "GAIN  +6.40", size=8.5, anchor="middle", weight=600)
    knob(s, 316, 72, 14, 18, 0.995, label="OUTPUT", value="−0.10", label_dy=33, size=7)
    knob(s, 386, 72, 14, 18, 0.2, label="CHARACTER", value="2.00", label_dy=33, size=7)
    key(s, 436, 48, 92, 22, "TRUE PEAK", on=True, size=7, led=True)
    key(s, 436, 76, 92, 22, "GAIN MATCH", size=7, led=True)
    key(s, 436, 104, 92, 22, "DC FILTER", size=7, led=True)
    tube(s, 604, 48, 5, 76, 0.72)
    tube(s, 611, 48, 5, 76, 0.70)
    tube(s, 624, 48, 18, 76, 0.28, from_top=True, segments=10)
    tube(s, 655, 48, 5, 76, 0.66)
    tube(s, 662, 48, 5, 76, 0.65)
    s.text(610, 133, "IN", size=7, fill=DIM, anchor="middle", weight=600)
    s.text(633, 133, "GR", size=7, fill=DIM, anchor="middle", weight=600)
    s.text(661, 133, "OUT", size=7, fill=DIM, anchor="middle", weight=600)

    # Rack (8, 146, 704, 82)
    s.rect(8, 146, 704, 82, fill=PANEL, stroke=EDGE, r=8)
    for x in (116, 304, 584):
        s.line(x, 152, x, 222, stroke="#b9b9b9")
        chevron(s, x, 158)
    # LIFT
    power(s, 22, 152, w=22, h=12)
    s.text(50, 162, "LIFT", size=8, weight=700, spacing=1)
    knob(s, 52, 188, 11, 14, 0.3, label="AMOUNT", value="+3.0", label_dy=24, size=6.5)
    tube(s, 84, 176, 5, 28, 0.4)
    # SOFT CLIP
    power(s, 126, 152, w=22, h=12)
    s.text(154, 162, "SOFT CLIP", size=8, weight=700, spacing=1)
    knob(s, 152, 188, 11, 14, 0.5, label="MIX", value="50 %", label_dy=24, size=6.5)
    s.text(242, 178, "SHAPE", size=6.5, fill=DIM, anchor="middle", weight=600)
    for i, name in enumerate(("LOW", "MID", "HIGH")):
        key(s, 186 + i * 38, 184, 36, 18, name, on=(i == 1), size=6.5)
    # LIMITER
    s.text(316, 162, "LIMITER", size=8, weight=700, spacing=1)
    s.text(399, 178, "STYLE", size=6.5, fill=DIM, anchor="middle", weight=600)
    for i, name in enumerate(("OPEN", "BAL", "TIGHT", "HARD")):
        key(s, 316 + i * 42, 184, 40, 18, name, on=(i == 1), size=6.5)
    knob(s, 510, 188, 11, 14, 0.0, label="TRANS", value="0 %", label_dy=24, size=6.5)
    key(s, 530, 180, 16, 16, "∞", on=True, size=9)
    knob(s, 564, 188, 11, 14, 0.0, label="SUSTAIN", value="0 %", label_dy=24, size=6.5)
    # PUNCH
    power(s, 594, 152, w=22, h=12, on=False)
    s.text(622, 162, "PUNCH", size=8, weight=700, spacing=1)
    knob(s, 624, 188, 11, 14, 0.0, label="AMOUNT", value="0 %", label_dy=24, size=6.5)

    dim_note(s, 10, 246, "Compact view, base 720 × 236 units. No graph; every parameter stays reachable.")
    s.save("layout-compact")


if __name__ == "__main__":
    full()
    spectrum()
    compact()
    print("wrote", HERE)
