"""PNG plots of analysed renders.

Every function takes `runs`, a list of (name, result) pairs where result is
what `analysis.analyze` returned, and draws all of them into the same axes:
one render for analyze.py, two for compare.py. A render keeps its colour in
every plot (first blue, second orange, third aqua).

Needs matplotlib. Nothing is shown on screen; figures go straight to files.
"""
from __future__ import annotations

import os

import numpy as np
from matplotlib.figure import Figure
from matplotlib.transforms import offset_copy

INK = "#191919"
INK2 = "#666666"
GRID = "#e7e7e7"
AXIS = "#c2c2c2"
SHADE = "#f0f0f0"
SERIES = ["#257de0", "#f47230", "#00b894"]
DPI = 110


def _color(i: int) -> str:
    return SERIES[min(i, len(SERIES) - 1)]


def _style(ax, xlabel: str | None = None, ylabel: str | None = None, title: str | None = None,
           note: str | None = None) -> None:
    """Axes chrome. `note` is small text between the title and the plot (numbers that belong to the panel)."""
    ax.set_facecolor("white")
    ax.grid(True, which="major", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(AXIS)
    ax.tick_params(colors=INK2, labelsize=8, length=3, color=AXIS, which="both")
    if xlabel:
        ax.set_xlabel(xlabel, color=INK2, fontsize=9)
    if ylabel:
        ax.set_ylabel(ylabel, color=INK2, fontsize=9)
    lines = (note.count("\n") + 1) if note else 0
    if title:
        ax.set_title(title, color=INK, fontsize=10, loc="left", pad=6.0 + 11.5 * lines)
    if note:
        above = offset_copy(ax.transAxes, fig=ax.figure, y=4.0, units="points")
        ax.text(0.0, 1.0, note, transform=above, ha="left", va="bottom", fontsize=8, color=INK2, linespacing=1.35)


def _legend(ax, **kw) -> None:
    handles, labels = ax.get_legend_handles_labels()
    if len(handles) >= 2:
        ax.legend(frameon=False, fontsize=8, labelcolor=INK2, **kw)


def _note(ax, text: str, loc: str = "lower right") -> None:
    x, ha = (0.98, "right") if "right" in loc else (0.02, "left")
    y, va = (0.04, "bottom") if "lower" in loc else (0.96, "top")
    ax.text(x, y, text, transform=ax.transAxes, ha=ha, va=va, fontsize=8, color=INK2, linespacing=1.4,
            bbox={"facecolor": "white", "edgecolor": "none", "alpha": 0.85, "pad": 2.0})


def _log_freq_axis(ax, lo: float, hi: float) -> None:
    ax.set_xscale("log")
    ax.set_xlim(lo, hi)
    ticks = [t for t in (20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000) if lo <= t <= hi]
    ax.set_xticks(ticks)
    ax.set_xticklabels([f"{t // 1000}k" if t >= 1000 else str(t) for t in ticks])
    ax.minorticks_off()


def _trace(tr: dict) -> tuple[np.ndarray, np.ndarray]:
    y = np.array([np.nan if v is None else v for v in tr["db"]], dtype=np.float64)
    return tr["t0_ms"] + tr["dt_ms"] * np.arange(len(y)), y


def _by_kind(res: dict, kind: str) -> list[tuple[str, dict]]:
    return [(n, s) for n, s in res["segments"].items() if s.get("kind") == kind]


def _span_limits(values: list[np.ndarray], min_span: float, margin: float = 0.08) -> tuple[float, float]:
    v = np.concatenate([np.ravel(a) for a in values]) if values else np.zeros(1)
    v = v[np.isfinite(v)]
    if not len(v):
        return -1.0, 1.0
    lo, hi = float(np.min(v)), float(np.max(v))
    if hi - lo < min_span:
        mid = 0.5 * (hi + lo)
        lo, hi = mid - 0.5 * min_span, mid + 0.5 * min_span
    pad = margin * (hi - lo)
    return lo - pad, hi + pad


def _save(fig: Figure, path: str, runs: list, what: str) -> str:
    names = " against ".join(n for n, _ in runs)
    fig.suptitle(f"{names}: {what}", color=INK, fontsize=11, x=0.01, ha="left")
    fig.savefig(path, dpi=DPI, facecolor="white")
    return path


# ---------------------------------------------------------------------------------------

def plot_sweep(runs: list, path: str) -> str | None:
    """Magnitude of the transfer function at low level, 30 Hz to 20 kHz."""
    data = [(n, _by_kind(r, "sweep")) for n, r in runs]
    if not any(d for _, d in data):
        return None
    fig = Figure(figsize=(9.0, 4.4), layout="constrained")
    ax = fig.add_subplot(111)
    ys, notes = [], []
    for i, (name, segs) in enumerate(data):
        for _seg_name, s in segs[:1]:
            f, m = np.array(s["freqs_hz"]), np.array(s["mag_db"])
            ax.plot(f, m, color=_color(i), lw=1.8, marker="o", ms=3.5, label=name)
            ys.append(m)
            notes.append(f"{name}: gain {s['gain_db']:+.2f} dB, largest deviation {s['max_dev_db']:.2f} dB")
    _style(ax, "frequency (Hz)", "output against input (dB)", "Response at -20 dB input (nothing should limit)",
           "\n".join(notes))
    _log_freq_axis(ax, 25.0, 22000.0)
    ax.set_ylim(*_span_limits(ys, 1.0))
    _legend(ax, loc="upper right")
    return _save(fig, path, runs, "sweep response")


def plot_static(runs: list, path: str) -> str | None:
    """Static curves: peak level curve, gain against input level, waveform curve, distortion."""
    if not any(_by_kind(r, "ramp") or _by_kind(r, "steps") for _, r in runs):
        return None
    fig = Figure(figsize=(11.5, 8.6), layout="constrained")
    a_lvl, a_gain, a_wave, a_thd = (fig.add_subplot(2, 2, k) for k in (1, 2, 3, 4))
    wave_notes, lims = [], []
    for i, (name, res) in enumerate(runs):
        col = _color(i)
        for _n, s in _by_kind(res, "ramp")[:1]:
            c = s["curve"]
            a_lvl.plot(c["in_db"], c["out_db"], color=col, lw=1.8, label=f"{name}: ramp, peak per cycle")
            a_gain.plot(c["in_db"], c["gain_db"], color=col, lw=1.8, label=f"{name}: ramp, peak per cycle")
            lims.append(np.array(c["in_db"]))
            w = s["wave_curve"]
            if w:
                xi, ym, sd = np.array(w["in"]), np.array(w["out_mean"]), np.array(w["out_std"])
                a_wave.fill_between(xi, ym - sd, ym + sd, color=col, alpha=0.18, linewidth=0)
                a_wave.plot(xi, ym, color=col, lw=1.8, label=name)
            wave_notes.append(f"{name}: {s['shape']}, scatter {s['scatter_db']:.1f} dB")
        for _n, s in _by_kind(res, "steps"):
            ins = [r["in_db"] for r in s["steps"]]
            a_lvl.plot(ins, [r["out_peak_db"] for r in s["steps"]], color=col, ls="none", marker="o", ms=5,
                       mec="white", mew=1.0, label=f"{name}: steps, sample peak" if _n == _by_kind(res, "steps")[0][0] else None)
            a_gain.plot(ins, [r["gain_db"] for r in s["steps"]], color=col, ls="none", marker="o", ms=5,
                        mec="white", mew=1.0, label=f"{name}: steps, fundamental" if _n == _by_kind(res, "steps")[0][0] else None)
            a_thd.plot(ins, [max(r["thd_db"], -120.0) for r in s["steps"]], color=col, lw=1.2, marker="o", ms=5,
                       mec="white", mew=1.0, label=name if _n == _by_kind(res, "steps")[0][0] else None)
            lims.append(np.array(ins))
    lo, hi = _span_limits(lims, 10.0, 0.03)
    a_lvl.plot([lo, hi], [lo, hi], color=AXIS, lw=1.0, zorder=1)
    a_lvl.set_xlim(lo, hi)
    a_gain.set_xlim(lo, hi)
    a_thd.set_xlim(lo, hi)
    a_wave.plot([-2.2, 2.2], [-2.2, 2.2], color=AXIS, lw=1.0, zorder=1)
    a_wave.set_xlim(-2.1, 2.1)
    a_wave.set_ylim(-1.6, 1.6)
    _style(a_lvl, "input level (dB, ceiling = 0)", "output level (dB)", "Level curve (grey: unity)")
    _style(a_gain, "input level (dB, ceiling = 0)", "gain (dB)", "Gain against input level")
    _style(a_wave, "input sample value", "output sample value",
           "Waveform curve, hot part of the ramp (band: spread)")
    a_thd.set_ylim(-126.0, 6.0)
    _style(a_thd, "input level (dB, ceiling = 0)", "THD (dB; anything under -120 drawn at -120)",
           "Harmonic distortion of the stepped sine")
    if wave_notes:
        _note(a_wave, "\n".join(wave_notes) + "\nthin line = memoryless shaper, wide band = gain riding", "lower right")
    for ax, loc in ((a_lvl, "upper left"), (a_gain, "lower left"), (a_wave, "upper left"), (a_thd, "upper left")):
        _legend(ax, loc=loc)
    return _save(fig, path, runs, "static curves")


def _fit_curve(b: dict, t_ms: np.ndarray) -> np.ndarray | None:
    """Gain in dB that the chosen recovery fit of one burst predicts, t_ms counted from the burst end."""
    if b.get("gain_pre_db") is None:
        return None
    if b.get("best_fit") == 2 and b.get("fit2"):
        f = b["fit2"]
        u = np.maximum(t_ms - f["hold_ms"], 0.0)
        d = f["offset_db"] + f["amp_db"] * (f["frac_fast"] * np.exp(-u / f["tau_fast_ms"])
                                            + (1.0 - f["frac_fast"]) * np.exp(-u / f["tau_slow_ms"]))
    elif b.get("fit1"):
        f = b["fit1"]
        d = f["offset_db"] + f["amp_db"] * np.exp(-np.maximum(t_ms - f["hold_ms"], 0.0) / f["tau_ms"])
    else:
        return None
    return b["gain_pre_db"] - d


def _ms(v, digits: int = 1) -> str:
    return "-" if v is None else f"{v:.{digits}f} ms"


def plot_bursts(runs: list, seg_name: str, path: str) -> str | None:
    """Gain trace of one burst segment: the whole segment, then the attack and the release of each burst."""
    data = [(n, r["segments"][seg_name]) for n, r in runs if seg_name in r["segments"]]
    if not data:
        return None
    ref = data[0][1]
    rows = ref["bursts"]
    if len(rows) <= 5:
        pick = list(range(len(rows)))
    else:
        iso = [i for i, b in enumerate(rows) if b.get("isolated")]
        last_train = (iso[0] - 1) if iso else len(rows) - 1
        pick = [0, last_train] + iso[:1]
    ncol = len(pick)
    fig = Figure(figsize=(max(10.5, 3.0 * ncol), 9.0), layout="constrained")
    gs = fig.add_gridspec(3, ncol)
    traces = [(n, s, *_trace(s["traces"]["gain"])) for n, s in data]
    ylim = _span_limits([y for *_x, y in traces], 2.0)
    seg_len = max(float(t[-1]) for _n, _s, t, _y in traces)

    ax = fig.add_subplot(gs[0, :])
    for b in rows:
        ax.axvspan(b["start_ms"], b["start_ms"] + b["length_ms"], color=SHADE, linewidth=0)
    for i, (name, _s, t, y) in enumerate(traces):
        ax.plot(t, y, color=_color(i), lw=1.4, label=name)
    ax.set_xlim(0.0, seg_len)
    ax.set_ylim(*ylim)
    _style(ax, "ms from the start of the segment", "gain (dB)",
           f"{seg_name}: gain of the {ref['carrier_hz']:g} Hz carrier, output against input "
           f"(resolution {ref['time_resolution_ms']:.1f} ms; grey: bursts)")
    _legend(ax, loc="lower right")

    blind = ref["blind_ms"]
    single = len(data) == 1
    for c, k in enumerate(pick):
        b0 = rows[k]
        st, en = b0["start_ms"], b0["start_ms"] + b0["length_ms"]
        looks = [s["bursts"][k]["lookahead_ms"] or 0.0 for _n, s in data]
        pre = float(np.clip(1.6 * max(looks) + 3.0 * blind, 12.0, 120.0))
        post = max(6.0, 3.0 * blind)
        nxt = rows[k + 1]["start_ms"] if k + 1 < len(rows) else seg_len
        win = max(b["bursts"][k]["window_ms"] or 0.0 for _n, b in data) or (nxt - en)
        win = min(win, 700.0)

        a1 = fig.add_subplot(gs[1, c])
        a1.axvspan(0.0, min(b0["length_ms"], post), color=SHADE, linewidth=0)
        a2 = fig.add_subplot(gs[2, c])
        a2.axvspan(-min(0.06 * win, b0["length_ms"]), 0.0, color=SHADE, linewidth=0)
        for i, (name, s, t, y) in enumerate(traces):
            sel = (t >= st - pre) & (t <= st + post)
            a1.plot(t[sel] - st, y[sel], color=_color(i), lw=1.6, label=name)
            sel = (t >= en - 0.06 * win) & (t <= en + win)
            a2.plot(t[sel] - en, y[sel], color=_color(i), lw=1.6, label=name)
        a1.set_xlim(-pre, post)
        a2.set_xlim(-0.06 * win, win)
        a1.set_ylim(*ylim)
        a2.set_ylim(*ylim)
        tag = " (isolated)" if b0.get("isolated") else ""
        _style(a1, "ms from burst start", "gain (dB)" if c == 0 else None,
               f"burst {k + 1}: {b0['length_ms']:g} ms{tag}, attack")
        _style(a2, "ms from burst end", "gain (dB)" if c == 0 else None, f"burst {k + 1}: release")
        if single:
            b = data[0][1]["bursts"][k]
            gr = b["gr_db"] if b["gr_db"] is not None else b["gr_peak_db"]
            _note(a1, f"look-ahead {_ms(b['lookahead_ms'])}\nreduction {gr:.2f} dB", "lower left")
            tt = np.linspace(blind, win, 400)
            fit = _fit_curve(b, tt)
            if fit is not None:
                a2.plot(tt, fit, color=INK, lw=4.5, alpha=0.16, zorder=1.5, solid_capstyle="butt", label="fit")
                if b["best_fit"] == 2:
                    f = b["fit2"]
                    text = (f"hold {'<= ' if f.get('hold_upper_bound') else ''}{_ms(f['hold_ms'])}\ntau {_ms(f['tau_fast_ms'], 0)} ({100 * f['frac_fast']:.0f} %) "
                            f"+ {_ms(f['tau_slow_ms'], 0)}\n1 dB after {_ms(b['recover_1db_ms'], 0)}")
                else:
                    f = b["fit1"]
                    text = (f"hold {'<= ' if f.get('hold_upper_bound') else ''}{_ms(f['hold_ms'])}\ntau {_ms(f['tau_ms'], 0)}\n"
                            f"1 dB after {_ms(b['recover_1db_ms'], 0)}")
                _note(a2, text + "\n(grey band: fit)", "lower right")
    return _save(fig, path, runs, f"gain around the bursts, {seg_name}")


def plot_probe(runs: list, path: str) -> str | None:
    """Band split: how much of the loud tone's reduction reaches each probe frequency."""
    names = [n for n, _s in _by_kind(runs[0][1], "probe")]
    if not names:
        return None
    fig = Figure(figsize=(max(9.0, 4.4 * len(names)), 7.4), layout="constrained")
    for c, seg_name in enumerate(names):
        a1 = fig.add_subplot(2, len(names), c + 1)
        a2 = fig.add_subplot(2, len(names), len(names) + c + 1)
        gains, notes, fl = [], [], None
        for i, (name, res) in enumerate(runs):
            s = res["segments"].get(seg_name)
            if not s:
                continue
            fl = s["loud_freq_hz"]
            f = np.array([p["freq_hz"] for p in s["probes"]])
            share = np.array([np.nan if p["band_share"] is None else p["band_share"] for p in s["probes"]])
            g = np.array([p["gain_db"] for p in s["probes"]])
            order = np.argsort(f)
            a1.plot(f[order], share[order], color=_color(i), lw=1.6, marker="o", ms=5.5, mec="white", mew=1.0, label=name)
            a2.plot(f[order], g[order], color=_color(i), lw=1.6, marker="o", ms=5.5, mec="white", mew=1.0,
                    label=f"{name}: probe")
            a2.plot([fl], [s["loud_gain_db"]], color=_color(i), ls="none", marker="s", ms=7, mec="white", mew=1.0,
                    label=f"{name}: loud tone")
            gains += [g, np.array([s["loud_gain_db"]])]
            for key, word in (("split_hz", "split above"), ("split_below_hz", "split below")):
                if s[key] is not None:
                    a1.plot([s[key]], [0.5], color=_color(i), ls="none", marker="D", ms=6, mec="white", mew=1.0)
                    notes.append(f"{name}: {word} at {s[key]:.0f} Hz (diamond: share crosses 0.5)")
            if s["split_hz"] is None and s["split_below_hz"] is None:
                notes.append(f"{name}: no split seen")
        for ax in (a1, a2):
            if fl:
                ax.axvline(fl, color=AXIS, lw=1.0, zorder=1)
            _log_freq_axis(ax, 30.0, 20000.0)
        a1.set_ylim(-0.15, 1.25)
        a2.set_ylim(*_span_limits(gains + [np.zeros(1)], 2.0))
        _style(a1, "probe frequency (Hz)", "share of the loud tone's reduction" if c == 0 else None,
               f"{seg_name}: loud tone at {fl:g} Hz (grey line)", "\n".join(notes))
        _style(a2, "probe frequency (Hz)", "gain (dB)" if c == 0 else None, "gain of the probe and of the loud tone")
        _legend(a1, loc="lower left")
        _legend(a2, loc="lower right")
    return _save(fig, path, runs, "band split (1 = reduced with the loud tone, 0 = untouched)")


def plot_program(runs: list, path: str) -> str | None:
    """Short-time gain through the noise and chord level steps and the mix, and the mix's spectrum change."""
    ref = runs[0][1]
    steps = [n for n, _s in _by_kind(ref, "level_step")]
    mixes = [n for n, _s in _by_kind(ref, "mix")]
    if not steps and not mixes:
        return None
    panels = steps + mixes
    rows = len(panels) + (1 if mixes else 0)
    fig = Figure(figsize=(11.0, 2.7 * rows + 0.6), layout="constrained")
    for p, seg_name in enumerate(panels):
        ax = fig.add_subplot(rows, 1, p + 1)
        ys, notes = [], []
        for i, (name, res) in enumerate(runs):
            s = res["segments"].get(seg_name)
            if not s:
                continue
            t, y = _trace(s["traces"]["gain"])
            ax.plot(t, y, color=_color(i), lw=1.3, label=name)
            ys.append(y)
            if s["kind"] == "level_step":
                if i == 0:
                    ax.axvspan(s["step_up_ms"], s["step_down_ms"], color=SHADE, linewidth=0, zorder=0)
                notes.append(f"{name}: {s['gain_before_db']:+.2f} / {s['gain_during_db']:+.2f} / "
                             f"{s['gain_after_db']:+.2f} dB, distortion {s['distortion_during_db']:.0f} dB during")
            else:
                notes.append(f"{name}: {s['loudness_in_lufs']:.1f} -> {s['loudness_out_lufs']:.1f} LUFS, "
                             f"crest {s['crest_in_db']:.1f} -> {s['crest_out_db']:.1f} dB")
        ax.set_ylim(*_span_limits(ys, 2.0))
        ax.margins(x=0.0)
        what = "grey: the loud part" if seg_name in steps else "programme material"
        _style(ax, "ms from the start of the segment", "10 ms RMS gain (dB)", f"{seg_name} ({what})", "\n".join(notes))
        _legend(ax, loc="lower left")
    if mixes:
        ax = fig.add_subplot(rows, 1, rows)
        ys = []
        for i, (name, res) in enumerate(runs):
            s = res["segments"].get(mixes[0])
            if not s:
                continue
            f = [b["hz"] for b in s["spectrum"]]
            d = [b["diff_db"] for b in s["spectrum"]]
            ax.plot(f, d, color=_color(i), lw=1.6, marker="o", ms=5.5, mec="white", mew=1.0, label=name)
            ys.append(np.array(d))
        _log_freq_axis(ax, 22.0, 22000.0)
        ax.set_ylim(*_span_limits(ys, 2.0))
        _style(ax, "octave band (Hz)", "output against input (dB)", f"{mixes[0]}: long-term spectrum change")
        _legend(ax, loc="lower left")
    return _save(fig, path, runs, "programme material")


def plot_stereo(runs: list, path: str) -> str | None:
    """Level of the quiet tones while low bursts are reduced: cross-band and cross-channel coupling."""
    ref = runs[0][1]
    panels = []
    for seg_name, s in _by_kind(ref, "cross_band") + _by_kind(ref, "stereo"):
        for tname in s["traces"]:
            panels.append((seg_name, tname))
    if not panels:
        return None
    fig = Figure(figsize=(11.0, 2.6 * len(panels) + 0.6), layout="constrained")
    for p, (seg_name, tname) in enumerate(panels):
        ax = fig.add_subplot(len(panels), 1, p + 1)
        ys, notes = [], []
        for i, (name, res) in enumerate(runs):
            s = res["segments"].get(seg_name)
            if not s or tname not in s["traces"]:
                continue
            t, y = _trace(s["traces"][tname])
            ax.plot(t, y, color=_color(i), lw=1.5, label=name)
            ys.append(y)
            ch, freq = tname.split("_")
            if s["kind"] == "stereo":
                tone = next(tn for tn in s["right"]["tones"] if f"{int(round(tn['freq_hz']))}Hz" == freq)
                bursts = s["left"]["bursts"]
                link = "-" if tone["link"] is None else f"{tone['link']:.2f}"
                notes.append(f"{name}: dips {tone['dip_mean_db']:.2f} dB while the left burst is at "
                             f"{s['left']['burst_gain_db']:+.2f} dB, link {link}")
            else:
                tone = s["channels"][ch]["tones"][0]
                bursts = tone["bursts"]
                cp = "-" if tone["coupling"] is None else f"{tone['coupling']:.2f}"
                notes.append(f"{name}: dips {tone['dip_mean_db']:.2f} dB while the burst is at "
                             f"{s['channels'][ch]['burst_gain_db']:+.2f} dB, coupling {cp}")
            if i == 0:
                for b in bursts:
                    ax.axvspan(b["start_ms"], b["start_ms"] + b["length_ms"], color=SHADE, linewidth=0, zorder=0)
        ch, freq = tname.split("_")
        side = {"L": "left", "R": "right"}.get(ch, ch)
        where = "left-only" if ref["segments"][seg_name]["kind"] == "stereo" else "same-channel"
        ax.set_ylim(*_span_limits(ys, 2.0))
        ax.margins(x=0.0)
        _style(ax, "ms from the start of the segment", "gain (dB)",
               f"{seg_name}: quiet {freq.replace('Hz', ' Hz')} tone, {side} channel (grey: {where} "
               f"{ref['segments'][seg_name]['burst_freq_hz']:g} Hz bursts)", "\n".join(notes))
        _legend(ax, loc="lower left")
    return _save(fig, path, runs, "cross-band and stereo coupling")


def plot_all(runs: list, out_dir: str, prefix: str) -> list[str]:
    """Write every plot as out_dir/<prefix>-<what>.png. Returns the paths that were written."""
    os.makedirs(out_dir, exist_ok=True)

    def p(what: str) -> str:
        return os.path.join(out_dir, f"{prefix}-{what}.png")

    out = [plot_sweep(runs, p("sweep")), plot_static(runs, p("static"))]
    for seg_name, _s in _by_kind(runs[0][1], "bursts"):
        out.append(plot_bursts(runs, seg_name, p(seg_name)))
    out += [plot_probe(runs, p("probe")), plot_program(runs, p("program")), plot_stereo(runs, p("stereo"))]
    return [o for o in out if o]
