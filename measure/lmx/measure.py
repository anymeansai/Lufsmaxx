"""Measurements: one function per segment kind.

Every function takes the dry signal `x` and the aligned render `y` (both
float64, frames x channels, same length, already in the limiter's own domain,
see `to_limiter_domain`), the sample rate and the manifest entry of one
segment. It returns a plain dict of numbers that json.dump accepts after
`io.to_jsonable`.

Conventions used in every result:
  * levels and gains are in dB; 0 dB is the limiter's ceiling
  * gains are output against input: negative = the limiter turned it down
  * times are in milliseconds
  * "traces" holds curves over time: {"t0_ms", "dt_ms", "db": [...]} with t0
    counted from the start of the segment; None marks instants with no reading
  * segments that are the same on both channels are measured on the left one
"""
from __future__ import annotations

import numpy as np
from scipy import optimize, signal

from . import dsp
from .dsp import db, db10
from .io import Manifest

FADE_S = 0.010          # longest fade the generator puts at a segment edge
LOOKAHEAD_MAX_S = 0.100  # the gain is assumed not to move earlier than this before a burst


def to_limiter_domain(dry: np.ndarray, render: np.ndarray, ceiling_db: float = -0.1,
                      threshold_db: float = 0.0) -> tuple[np.ndarray, np.ndarray, float]:
    """Remove the limiter's input and output gain.

    The dry signal is divided by the threshold and the render by the ceiling, so
    in both the limiter's ceiling is 0 dB. Returns (x, y, makeup_db) with
    makeup_db = ceiling_db - threshold_db, the gain that was taken out of the
    render relative to the dry file.
    """
    return dry * dsp.lin(-threshold_db), render * dsp.lin(-ceiling_db), float(ceiling_db - threshold_db)


def _f(v) -> float:
    return float(v)


def _trace(values: np.ndarray, fs: float, step: int, first: int = 0, digits: int = 3) -> dict:
    """Pack a per-sample curve for JSON: every `step`-th value, rounded, NaN as None."""
    v = np.asarray(values, dtype=np.float64)[first::step]
    return {
        "t0_ms": 1000.0 * first / fs,
        "dt_ms": 1000.0 * step / fs,
        "db": [None if not np.isfinite(a) else round(float(a), digits) for a in v],
    }


# ---------------------------------------------------------------------------------------
# impulse
# ---------------------------------------------------------------------------------------

def measure_impulse(x: np.ndarray, y: np.ndarray, fs: float, seg: dict, half: int = 64) -> dict:
    """Sync impulse (kind "impulse").

      offset_samples   where the largest output sample sits, relative to the input impulse
                       (0 when the alignment is right)
      peak, polarity   that sample's value and sign
      peak_db          its level; in_peak_db the input impulse; gain_db the difference
      energy_db        energy within +-64 samples of the peak against the input impulse
                       (0 = the impulse came through whole)
      pre_ringing_db   energy in the 64 samples before the peak, relative to energy_db's window
      post_ringing_db  the same for the 64 samples after the peak
      outside_db       energy further than 64 samples away (within the segment), same reference
    """
    p0 = seg["start"]
    a_in = x[p0, 0]
    lo, hi = max(0, p0 - 2048), min(len(y), p0 + seg["length"])
    w = y[lo:hi, 0]
    k = int(np.argmax(np.abs(w)))
    pk = float(w[k])
    a, b = max(0, k - half), min(len(w), k + half + 1)
    e_win = float(np.sum(w[a:b] ** 2))
    e_pre = float(np.sum(w[a:k] ** 2))
    e_post = float(np.sum(w[k + 1:b] ** 2))
    e_out = float(np.sum(w ** 2)) - e_win
    ref = max(e_win, 1e-30)
    return {
        "offset_samples": lo + k - p0,
        "peak": pk,
        "polarity": 1 if pk * a_in >= 0.0 else -1,
        "peak_db": _f(db(pk)),
        "in_peak_db": _f(db(a_in)),
        "gain_db": _f(db(pk) - db(a_in)),
        "energy_db": _f(db10(e_win / max(a_in * a_in, 1e-30))),
        "pre_ringing_db": _f(db10(e_pre / ref)),
        "post_ringing_db": _f(db10(e_post / ref)),
        "outside_db": _f(db10(max(e_out, 0.0) / ref)),
    }


# ---------------------------------------------------------------------------------------
# sweep
# ---------------------------------------------------------------------------------------

def measure_sweep(x: np.ndarray, y: np.ndarray, fs: float, seg: dict, per_octave: int = 6,
                  f_lo: float = 30.0, f_hi: float = 20000.0, flat_tol_db: float = 0.1) -> dict:
    """Low-level sweep (kind "sweep"): magnitude of the transfer function out/in.

    The spectra of the whole segment are compared in 1/6-octave bands:
    H = sum(Y * conj(X)) / sum(|X|^2) over each band, which keeps only the part
    of the output that is linearly related to the input.

      freqs_hz, mag_db   the response at 1/6-octave points from 30 Hz to 20 kHz
      gain_db            its median (the broadband gain at this low level)
      max_dev_db         largest distance of any point from that median
      flat               True when max_dev_db is within 0.1 dB
      not_flat           the points that are further away than that: [{"hz", "dev_db"}]
    """
    a, b = seg["start"] - 1024, seg["start"] + seg["length"] + 4096
    a, b = max(a, 0), min(b, len(x))
    X = np.fft.rfft(x[a:b, 0])
    Y = np.fft.rfft(y[a:b, 0])
    f = np.fft.rfftfreq(b - a, 1.0 / fs)
    f_hi = min(f_hi, 0.45 * fs, seg.get("f1", f_hi))
    centres = dsp.fraction_octave_centres(max(f_lo, seg.get("f0", f_lo)), f_hi, per_octave)
    edge = 2.0 ** (0.5 / per_octave)
    mags = []
    for fc in centres:
        sel = (f >= fc / edge) & (f < fc * edge)
        num = np.sum(Y[sel] * np.conj(X[sel]))
        den = np.sum(np.abs(X[sel]) ** 2)
        mags.append(_f(db(abs(num) / max(den, 1e-30))))
    mags = np.array(mags)
    gain = float(np.median(mags))
    dev = mags - gain
    return {
        "freqs_hz": [round(float(c), 2) for c in centres],
        "mag_db": [round(float(m), 4) for m in mags],
        "gain_db": gain,
        "max_dev_db": _f(np.max(np.abs(dev))),
        "flat": bool(np.max(np.abs(dev)) <= flat_tol_db),
        "not_flat": [{"hz": round(float(c), 2), "dev_db": round(float(d), 4)}
                     for c, d in zip(centres, dev) if abs(d) > flat_tol_db],
    }


# ---------------------------------------------------------------------------------------
# steps
# ---------------------------------------------------------------------------------------

def measure_steps(x: np.ndarray, y: np.ndarray, fs: float, seg: dict,
                  skip_after_s: float = 0.040, skip_before_s: float = 0.020) -> dict:
    """Stepped sine (kind "steps"): the static level curve.

    Each step is measured over its steady part: the first 40 ms after the step
    are skipped (attack), and the last 20 ms (a look-ahead limiter already moves
    for the next step there). The fundamental and all harmonics below 0.47 fs
    are fitted together.

    steps: one entry per level
      in_db, out_db      level of the fundamental at the input and the output
      gain_db            out_db - in_db
      out_peak_db        largest output sample in the steady part
      out_peak_step_db   largest output sample anywhere in the step (shows overshoot at the step)
      thd_db             harmonics against the fundamental at the output
      thdn_db            everything that is not the fundamental against the fundamental
    Summary:
      gain_lowest_db     gain of the quietest step
      threshold_in_db    input level where the gain has dropped 0.1 dB under gain_lowest_db
                         (interpolated between steps; None when it never drops)
      max_out_db, max_out_peak_db   highest fundamental level and highest steady sample peak
    """
    f0 = float(seg["freq"])
    step = int(seg["step"])
    na, nb = int(round(skip_after_s * fs)), int(round(skip_before_s * fs))
    freqs = f0 * np.arange(1, int(0.47 * fs / f0) + 1)
    rows = []
    for i, _level in enumerate(seg["levels_db"]):
        s = seg["start"] + i * step
        a, b = s + na, s + step - nb
        cx = dsp.tone_fit(x[a:b, 0], fs, freqs)
        cy = dsp.tone_fit(y[a:b, 0], fs, freqs)
        fund = max(abs(cy[0]), 1e-30)
        w = np.maximum(signal.windows.blackmanharris(b - a, sym=False), 0.0)
        rest = y[a:b, 0] - dsp.tone_model(cy[:1], fs, freqs[:1], b - a)
        thdn = np.sqrt(np.sum(w * rest * rest) / np.sum(w)) * np.sqrt(2.0) / fund
        rows.append({
            "in_db": _f(db(abs(cx[0]))),
            "out_db": _f(db(abs(cy[0]))),
            "gain_db": _f(db(abs(cy[0])) - db(abs(cx[0]))),
            "out_peak_db": _f(db(dsp.peak(y[a:b, 0]))),
            "out_peak_step_db": _f(db(dsp.peak(y[s:s + step, 0]))),
            "thd_db": _f(db(np.sqrt(np.sum(np.abs(cy[1:]) ** 2)) / fund)),
            "thdn_db": _f(db(thdn)),
        })
    gains = np.array([r["gain_db"] for r in rows])
    ins = np.array([r["in_db"] for r in rows])
    order = np.argsort(ins)
    g0 = gains[order[0]]
    thr = None
    for j in range(1, len(order)):
        ga, gb = gains[order[j - 1]] - g0, gains[order[j]] - g0
        if gb < -0.1 <= ga:
            ia, ib = ins[order[j - 1]], ins[order[j]]
            thr = float(ia + (ib - ia) * (-0.1 - ga) / (gb - ga))
            break
    return {
        "freq_hz": f0,
        "steps": rows,
        "gain_lowest_db": float(g0),
        "threshold_in_db": thr,
        "max_out_db": _f(max(r["out_db"] for r in rows)),
        "max_out_peak_db": _f(max(r["out_peak_db"] for r in rows)),
    }


# ---------------------------------------------------------------------------------------
# ramp
# ---------------------------------------------------------------------------------------

def _binned_curve(xs: np.ndarray, ys: np.ndarray, edges: np.ndarray):
    idx = np.clip(np.digitize(xs, edges) - 1, 0, len(edges) - 2)
    n = np.bincount(idx, minlength=len(edges) - 1).astype(np.float64)
    sx = np.bincount(idx, weights=xs, minlength=len(edges) - 1)
    sy = np.bincount(idx, weights=ys, minlength=len(edges) - 1)
    syy = np.bincount(idx, weights=ys * ys, minlength=len(edges) - 1)
    ok = n > 0
    mx = np.where(ok, sx / np.maximum(n, 1), np.nan)
    my = np.where(ok, sy / np.maximum(n, 1), np.nan)
    sd = np.sqrt(np.maximum(np.where(ok, syy / np.maximum(n, 1) - my * my, np.nan), 0.0))
    return mx, my, sd, n


def measure_ramp(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Slow amplitude ramp (kind "ramp"): the static transfer curve, two ways.

    Per cycle of the sine: the largest input sample against the largest output
    sample. This is the curve a limiter is specified by.
      curve.in_db, curve.out_db, curve.gain_db   one point per cycle
      linear_gain_db    median gain of the cycles more than 12 dB under the ceiling
      threshold_in_db   input peak level above which the gain stays more than 0.1 dB under
                        linear_gain_db (None when it never does)
      max_out_peak_db   highest output peak; gain_top_db the gain of the loudest cycles

    Per sample: output sample against input sample, for the cycles whose input
    peak is above -3 dB. A memoryless wave-shaper maps each input value to one
    output value, so this is a thin line. A limiter that rides the gain maps one
    input value to many outputs, so it is a wide band.
      wave_curve.in, .out_mean, .out_std   the curve in 81 bins of the input sample value
      scatter_db        spread around the curve (fitted in 400 bins), as energy relative to the
                        output, minimised over a +-2 sample shift so a small alignment error
                        does not count; scatter_shift_samples is the shift that won
      shape             "linear" (gain never moves more than 0.1 dB), "memoryless" (scatter under
                        -35 dB), "gain-riding" (above -25 dB) or "mixed"
    """
    f0 = float(seg["freq"])
    per = int(round(fs / f0))
    n_cyc = seg["length"] // per
    s = seg["start"]
    xi, yi = x[:, 0], y[:, 0]
    in_pk, out_pk = [], []
    for c in range(1, n_cyc - 1):  # first and last cycle carry the fades
        a = s + c * per
        in_pk.append(dsp.peak(xi[a:a + per]))
        out_pk.append(dsp.peak(yi[a:a + per]))
    in_db, out_db = db(in_pk), db(out_pk)
    gain = out_db - in_db
    low = in_db < -12.0
    g_lin = float(np.median(gain[low])) if np.any(low) else float(gain[0])
    # the threshold is the last time the gain is still at its linear value on the way up
    # (a release tail left over from the segment before must not count)
    at_lin = np.where(gain >= g_lin - 0.1)[0]
    thr = float(in_db[at_lin[-1] + 1]) if len(at_lin) and at_lin[-1] + 1 < len(gain) else None
    top = in_db >= np.max(in_db) - 0.5

    # waveform-level curve from the hot part
    hot = np.where(np.asarray(in_pk) >= dsp.lin(-3.0))[0]
    result_wave, scatter, shift_best = None, dsp.DB_FLOOR, 0.0
    if len(hot):
        a = s + (int(hot[0]) + 1) * per
        b = s + (int(hot[-1]) + 2) * per
        xs = xi[a:b]
        lim = max(dsp.peak(xs), 1e-9)
        fine = np.linspace(-lim, lim, 401)
        best = None
        yl = yi[a - 4:b + 4]
        grid = np.arange(len(yl), dtype=np.float64)
        base = np.arange(b - a, dtype=np.float64) + 4.0
        for shift in np.arange(-2.0, 2.01, 0.25):
            ys = np.interp(base + shift, grid, yl)
            mx, my, _sd, n = _binned_curve(xs, ys, fine)
            ok = n > 0
            resid = ys - np.interp(xs, mx[ok], my[ok])
            sc = float(db10(np.sum(resid ** 2) / max(np.sum(ys ** 2), 1e-30)))
            if best is None or sc < best[0]:
                best = (sc, float(shift), ys)
        scatter, shift_best, ys = best
        coarse = np.linspace(-lim, lim, 82)
        mx, my, sd, n = _binned_curve(xs, ys, coarse)
        ok = n > 0
        result_wave = {
            "in": [round(float(v), 5) for v in mx[ok]],
            "out_mean": [round(float(v), 5) for v in my[ok]],
            "out_std": [round(float(v), 5) for v in sd[ok]],
        }
    moved = float(np.max(gain) - np.min(gain))
    if moved < 0.1:
        shape = "linear"
    elif scatter < -35.0:
        shape = "memoryless"
    elif scatter > -25.0:
        shape = "gain-riding"
    else:
        shape = "mixed"
    return {
        "freq_hz": f0,
        "curve": {
            "in_db": [round(float(v), 4) for v in in_db],
            "out_db": [round(float(v), 4) for v in out_db],
            "gain_db": [round(float(v), 4) for v in gain],
        },
        "linear_gain_db": g_lin,
        "threshold_in_db": thr,
        "max_out_peak_db": _f(np.max(out_db)),
        "gain_top_db": _f(np.mean(gain[top])),
        "wave_curve": result_wave,
        "scatter_db": float(scatter),
        "scatter_shift_samples": float(shift_best),
        "shape": shape,
    }


# ---------------------------------------------------------------------------------------
# gain trace of a carrier
# ---------------------------------------------------------------------------------------

def gain_trace(xs: np.ndarray, ys: np.ndarray, fs: float, freq: float, env: np.ndarray | None = None,
               periods: float = 2.0, null_freq: float | None = None) -> tuple[np.ndarray, np.ndarray]:
    """Gain of the carrier at `freq` over time: level at the output against the input.

    Both signals are demodulated at the carrier frequency and smoothed with the
    same zero-phase kernel (a Hann window of two carrier periods), which is the
    band-passed analytic signal; the trace is the ratio of the two.

    `env`, when given, is the known amplitude envelope of the input (bed and
    burst levels from the manifest). Both signals are divided by it first, so a
    burst 20 dB above the bed does not swamp the reading next to it: the trace
    is then a plain two-period average of the gain, also across burst edges.

    Time resolution: the trace answers a step in gain within 0.96 carrier
    periods (10-90 %), and a reading is influenced by what happens up to one
    period either side. At 1 kHz that is 1.0 ms and +-1 ms; at 80 Hz 12 ms and
    +-12.5 ms. Changes faster than this are smoothed, not missed.

    Returns (gain_db, valid). `valid` is False where the input carrier is absent
    (fades, silence); gain_db is NaN there.
    """
    kernel = dsp.demod_kernel(fs, freq if null_freq is None else null_freq, periods)
    if env is not None:
        e = np.maximum(env, 1e-12)
        xs, ys = xs / e, ys / e
    zx = dsp.demodulate(xs, fs, freq, kernel)
    zy = dsp.demodulate(ys, fs, freq, kernel)
    ax = np.abs(zx)
    ref = float(np.median(ax[ax > 0.0])) if np.any(ax > 0.0) else 1.0
    valid = ax > 0.5 * ref
    g = np.full(len(xs), np.nan)
    g[valid] = db(np.abs(zy[valid]) / ax[valid])
    return g, valid


def _first_true(mask: np.ndarray) -> int | None:
    idx = np.flatnonzero(mask)
    return int(idx[0]) if len(idx) else None


def _detrended_sd(v: np.ndarray) -> float:
    """Standard deviation around a straight line through v (a steady drift is not noise)."""
    v = np.asarray(v, dtype=np.float64)
    ok = np.isfinite(v)
    if np.sum(ok) < 4:
        return 0.0
    n = np.arange(len(v), dtype=np.float64)[ok]
    return float(np.std(v[ok] - np.polyval(np.polyfit(n, v[ok], 1), n)))


def _recovery_times(t: np.ndarray, deficit: np.ndarray, depth: float | None = None) -> tuple[dict, list[str]]:
    """Time from which the deficit stays within 3, 1 and 0.1 dB.

    Returns (times, upper_bounds). A time is None when the deficit is not back
    by the end of the window. When it is already within the limit at the first
    reading t[0], the time is t[0] if the gain did leave that band at the burst
    (`depth`, the deficit reached during the burst, is above the limit; the
    return happened where the trace cannot see it) and the key is listed in
    upper_bounds; it is 0 when the gain never left the band.
    """
    out, bounds = {}, []
    d = np.nan_to_num(deficit, nan=0.0)
    for name, lim in (("recover_3db_ms", 3.0), ("recover_1db_ms", 1.0), ("recover_01db_ms", 0.1)):
        over = np.flatnonzero(d > lim)
        if len(over) == 0:
            if depth is not None and depth > lim:
                out[name] = 1000.0 * float(t[0])
                bounds.append(name)
            else:
                out[name] = 0.0
        elif over[-1] >= len(d) - 2:
            out[name] = None
        else:
            out[name] = 1000.0 * float(t[over[-1] + 1])
    return out, bounds


def fit_recovery(t: np.ndarray, deficit: np.ndarray, offset_lo: float | None = None, offset_hi: float = 0.02) -> dict:
    """Fit the recovery of the gain after a burst.

    `t` is seconds after the end of the burst, `deficit` how far the gain is
    under its reference value, in dB (positive). Two models, both in dB, with
    u = max(t - hold, 0):

      fit1: offset + D * exp(-u / tau)
      fit2: offset + D * (w * exp(-u / tau_fast) + (1 - w) * exp(-u / tau_slow))

    `offset` is where the deficit settles. It is fitted too, between offset_lo
    and offset_hi, because the reference is often not the true resting gain:
    when the previous burst had not fully recovered, the gain ends up above the
    reference (negative offset). Fixing it at 0 would bias the time constants.
    offset_lo defaults to -max(3, 3 * largest deficit): with a slow release the
    reference can sit several dB under the resting gain.

    Nothing before t[0] is seen, so a hold shorter than t[0] cannot be told
    from one of exactly t[0] (the model is the same curve). The fit then
    reports hold_ms = t[0] (with amp_db the deficit there) and
    hold_upper_bound = True: read it as "the hold is t[0] or shorter".

    Each fit reports amp_db (D), hold_ms (the delay before the exponential
    starts), its time constants in ms, offset_db and rms_err_db, the RMS distance
    between model and data. best_fit is 2 only when the second time constant
    earns its place: it must cut the error by 40 % or more, the one-exponential
    error must be above 0.02 dB, and both parts must carry at least 5 % of the
    depth. Everything is None when the deficit never reaches 0.05 dB.
    """
    out = {"fit1": None, "fit2": None, "best_fit": None}
    ok = np.isfinite(deficit)
    t, d = np.asarray(t)[ok], np.asarray(deficit)[ok]
    if len(t) < 20 or np.max(d) < 0.05:
        return out
    if offset_lo is None:
        offset_lo = -max(3.0, 3.0 * float(np.max(d)))
    t_first = float(t[0])
    sel = np.unique(np.linspace(0, len(t) - 1, min(len(t), 1500)).astype(int))
    t, d = t[sel], d[sel]
    c0 = float(np.clip(np.median(d[-max(3, len(d) // 20):]), offset_lo, offset_hi))
    d0 = float(np.median(d[:5])) - c0
    tmax = float(t[-1])
    if d0 < 0.05:
        return out
    below = _first_true(d - c0 < 0.98 * d0)
    hold0 = float(t[below]) if below is not None else 0.0
    e_idx = _first_true(d - c0 < d0 / np.e)
    tau0 = max(float(t[e_idx]) - hold0, 1e-3) if e_idx is not None else tmax
    d_hi = 10.0 * d0 + 1.0

    def m1(p):
        return p[3] + p[0] * np.exp(-np.maximum(t - p[1], 0.0) / p[2])

    best1 = None
    for h0 in sorted({hold0, 0.0, min(2.0 * hold0, tmax)}):
        try:
            r = optimize.least_squares(lambda p: m1(p) - d, [d0, h0, tau0, c0],
                                       bounds=([0.0, 0.0, 1e-4, offset_lo], [d_hi, tmax, 100.0, offset_hi]),
                                       x_scale=[max(d0, 0.1), max(tmax / 10.0, 1e-3), tau0, 0.1])
        except ValueError:
            continue
        if best1 is None or r.cost < best1.cost:
            best1 = r
    if best1 is None:
        return out
    rms1 = float(np.sqrt(np.mean(best1.fun ** 2)))
    D, h, tau, c = (float(v) for v in best1.x)
    bound1 = h <= 1.05 * t_first
    if bound1:  # same curve, written with the hold at the first reading
        D, h = D * float(np.exp(-max(t_first - h, 0.0) / tau)), t_first
    out["fit1"] = {"amp_db": D, "hold_ms": 1000.0 * h, "hold_upper_bound": bool(bound1), "tau_ms": 1000.0 * tau,
                   "offset_db": c, "rms_err_db": rms1}
    out["best_fit"] = 1

    def m2(p):
        u = np.maximum(t - p[1], 0.0)
        return p[5] + p[0] * (p[2] * np.exp(-u / p[3]) + (1.0 - p[2]) * np.exp(-u / (p[3] * p[4])))

    best2 = None
    for w0, f1, ratio in ((0.5, 1.0 / 3.0, 9.0), (0.7, 0.5, 6.0), (0.3, 0.2, 10.0)):
        try:
            r = optimize.least_squares(lambda p: m2(p) - d, [D, h, w0, max(tau * f1, 2e-4), ratio, c],
                                       bounds=([0.0, 0.0, 0.0, 1e-4, 1.5, offset_lo],
                                               [d_hi, tmax, 1.0, 100.0, 1000.0, offset_hi]),
                                       x_scale=[max(d0, 0.1), max(tmax / 10.0, 1e-3), 0.3, tau, 5.0, 0.1])
        except ValueError:
            continue
        if best2 is None or r.cost < best2.cost:
            best2 = r
    if best2 is not None:
        rms2 = float(np.sqrt(np.mean(best2.fun ** 2)))
        D2, h2, w, t1, ratio, c2 = (float(v) for v in best2.x)
        bound2 = h2 <= 1.05 * t_first
        if bound2:
            u = max(t_first - h2, 0.0)
            ef, es = np.exp(-u / t1), np.exp(-u / (t1 * ratio))
            tot = w * ef + (1.0 - w) * es
            if tot > 0.0:
                D2, w, h2 = D2 * float(tot), float(w * ef / tot), t_first
        out["fit2"] = {"amp_db": D2, "hold_ms": 1000.0 * h2, "hold_upper_bound": bool(bound2), "frac_fast": w,
                       "tau_fast_ms": 1000.0 * t1, "tau_slow_ms": 1000.0 * t1 * ratio, "offset_db": c2,
                       "rms_err_db": rms2}
        if rms2 < 0.6 * rms1 and rms1 > 0.02 and 0.05 < w < 0.95:
            out["best_fit"] = 2
    return out


_BURST_KEYS = ("gain_pre_db", "gain_burst_db", "gain_burst_peak_db", "gr_db", "gr_peak_db",
               "gain_top_db", "lookahead_ms", "prefall_db", "fall_t10_ms", "fall_t50_ms", "fall_t90_ms", "fall_shape",
               "deficit_end_db", "hold_01db_ms", "recover_3db_ms", "recover_1db_ms", "recover_01db_ms",
               "window_ms", "deficit_final_db", "fit1", "fit2", "best_fit")


def measure_bursts(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Tone bursts over a quiet bed (kind "bursts"): attack, hold and release.

    The bed is a steady tone under the threshold. Whatever the limiter does to
    its gain shows as a change in the level of the bed, so the gain trace of the
    carrier (see `gain_trace`; the manifest's bed and burst levels are used as
    the known input envelope) is the limiter's gain over time.

    Top level:
      carrier_hz, time_resolution_ms (10-90 % of the trace), blind_ms (a reading is
      influenced by what happens within this time either side: one carrier period)
      rest_gain_db     gain of the bed before the first burst
      traces.gain      the gain trace over the whole segment

    bursts: one entry per burst. start_ms and length_ms place it in the segment.
      gain_pre_db         bed gain shortly before the burst (median of a 40 ms window that ends
                          100 ms before it, or closer when the previous burst leaves less room);
                          the resting gain when bursts follow each other within 150 ms
      gain_burst_db       carrier gain inside the burst (median of the trace, one period away from
                          both edges); None for bursts shorter than 3 periods
      gain_burst_peak_db  largest output sample against largest input sample inside the burst
      gr_db, gr_peak_db   gain reduction during the burst: gain_pre_db minus the two above
      gain_top_db         highest bed gain in the 100 ms before the burst: the gain right before
                          the limiter starts to react. Equal to gain_pre_db when the gain was at
                          rest, higher when it was still recovering from the burst before.
      lookahead_ms        how long before the burst the gain starts to fall: the last instant the
                          trace is within 0.1 dB of gain_top_db (or within 4 standard deviations of
                          the bed if that is more), counted back from the burst start. Only
                          readings that the burst itself cannot touch are used (up to blind_ms
                          before the burst), so 0 means "no fall earlier than blind_ms".
                          A fall that starts less than about 2 * blind_ms before the burst is
                          smeared by the detector and reads early (at 80 Hz a 9 ms look-ahead
                          reads about 12.5 ms): take look-ahead from the 1 kHz segments.
      prefall_db          how far the gain has fallen from gain_top_db, blind_ms before the burst
      fall_t10/50/90_ms   time before the burst start at which 10/50/90 % of the way from
                          gain_top_db to the gain in the burst is reached (negative: after the start)
      fall_shape          11 values: share of prefall_db reached at 0, 10 ... 100 % of the time
                          from the onset to blind_ms before the burst (0.5 in the middle for a
                          straight or symmetric fall); None without measurable look-ahead
      deficit_end_db      how far the bed gain is under gain_pre_db right after the burst
                          (blind_ms after its end)
      hold_01db_ms        time after the burst end until the gain has come back by 0.1 dB from
                          deficit_end_db
      recover_3db_ms, recover_1db_ms, recover_01db_ms
                          time after the burst end from which the gain stays within 3, 1 and
                          0.1 dB of gain_pre_db; 0 when it never left, None when it is not back
                          by the end of the window
      upper_bounds        names of the values above that are only an upper bound: the event
                          happened before the trace can see anything after the burst (blind_ms
                          after its end), so the value is blind_ms and the truth is that or less.
                          A fit whose hold is hidden the same way says so with hold_upper_bound.
      window_ms           how long the recovery could be watched; deficit_final_db what was
                          still missing at its end
      fit1, fit2, best_fit   exponential fits of the recovery, see `fit_recovery`; the "hold_ms"
                          inside a fit is the delay before the exponential starts

    Bursts with less than 60 ms of bed before them get no look-ahead values, and
    bursts with less than 100 ms of bed after them no recovery values (None).

    dense (only when some bursts are marked "isolated"): the train against the isolated burst.
      train_gr_peak_db    peak gain reduction of each burst in the train
      train_bed_gain_db   bed gain in the middle of each gap of the train
      after_train, after_isolated   the recovery after the last burst of the train and after the
                          isolated burst: deficit_end_db and recover_3db/1db/01db_ms, here measured
                          against rest_gain_db for both so that they can be compared (upper_bounds
                          as for a burst), and tau_ms, fit_hold_ms and fit_hold_upper_bound from
                          the one-exponential fit
      recover_1db_ratio, recover_01db_ratio, tau_ratio   train divided by isolated
                          (above 1: the limiter releases more slowly after dense material)
    """
    f0 = float(seg["freq"])
    per = fs / f0
    blind = int(round(per))
    s, n = seg["start"], seg["length"]
    pad = 4 * blind
    a, b = max(s - pad, 0), min(s + n + pad, len(x))
    off = s - a
    xs, ys = x[a:b, 0], y[a:b, 0]
    # Only the ratio of burst to bed level matters here: a common factor cancels in the trace.
    bed, top = float(dsp.lin(seg["bed_db"])), float(dsp.lin(seg["burst_db"]))
    env = np.full(len(xs), bed)
    marks = seg["bursts"]
    for m in marks:
        env[off + m["start"]: off + m["start"] + m["length"]] = top
    g_all, _valid = gain_trace(xs, ys, fs, f0, env)
    g = g_all[off:off + n]
    kernel = dsp.demod_kernel(fs, f0)
    fade = int(round(FADE_S * fs)) + blind

    def med(i0: int, i1: int) -> float:
        v = g[max(i0, 0):max(i1, 0)]
        v = v[np.isfinite(v)]
        return float(np.median(v)) if len(v) else float("nan")

    first = marks[0]["start"]
    lead0 = first - fade
    guard0 = int(min(LOOKAHEAD_MAX_S * fs, 0.6 * lead0))
    rest = med(max(first - guard0 - int(0.040 * fs), fade), first - guard0)

    rows = []
    windows = {}  # burst index -> (first, last + 1) sample of its recovery window
    floors = {}   # burst index -> lowest gain the trace shows at the burst
    for k, m in enumerate(marks):
        st, ln = m["start"], m["length"]
        en = st + ln
        prev_end = marks[k - 1]["start"] + marks[k - 1]["length"] if k else 0
        next_start = marks[k + 1]["start"] if k + 1 < len(marks) else n
        gap_before = st - (prev_end if k else fade)
        gap_after = (next_start if k + 1 < len(marks) else n - fade) - en
        row = {"start_ms": 1000.0 * st / fs, "length_ms": 1000.0 * ln / fs}
        if "isolated" in m:
            row["isolated"] = bool(m["isolated"])
        row.update({key: None for key in _BURST_KEYS})
        row["upper_bounds"] = []

        guard = int(min(LOOKAHEAD_MAX_S * fs, 0.6 * gap_before))
        own_pre = gap_before >= int(0.150 * fs) or k == 0
        w_hi = st - guard
        w_lo = max(w_hi - int(0.040 * fs), (prev_end + blind) if k else fade)
        g_pre = med(w_lo, w_hi) if own_pre else rest
        if not np.isfinite(g_pre):
            g_pre = rest
        pre_sd = _detrended_sd(g[max(w_lo, 0):w_hi]) if own_pre else 0.0
        row["gain_pre_db"] = g_pre

        # gain during the burst
        xin, yout = x[s + st:s + en, 0], y[s + st:s + en, 0]
        g_peak = float(db(dsp.peak(yout)) - db(dsp.peak(xin)))
        row["gain_burst_peak_db"] = g_peak
        row["gr_peak_db"] = g_pre - g_peak
        g_in = None
        if ln >= 3 * blind:
            g_in = med(st + blind, en - blind)
            row["gain_burst_db"] = g_in
            row["gr_db"] = g_pre - g_in
        lo_f, hi_f = max(st - blind, 0), min(en + blind + 1, n)
        floors[k] = g_in if g_in is not None else (
            float(np.nanmin(g[lo_f:hi_f])) if np.any(np.isfinite(g[lo_f:hi_f])) else float("nan"))

        # look-ahead: only readings the burst cannot touch
        thr = max(0.1, 4.0 * pre_sd)
        if gap_before >= int(0.060 * fs):
            # The reference is the highest gain in the search range, not gain_pre_db: while the
            # gain is still recovering from the burst before, it keeps rising until the fall begins.
            i_lo, i_hi = st - guard, st - blind
            seg_g = g[i_lo:i_hi + 1]
            fin = np.isfinite(seg_g)
            i_top = int(np.nanargmax(seg_g)) if np.any(fin) else 0
            g_top = float(seg_g[i_top]) if np.any(fin) else g_pre
            prefall = g_top - float(seg_g[-1]) if len(seg_g) and np.isfinite(seg_g[-1]) else 0.0
            row["gain_top_db"] = g_top
            row["prefall_db"] = prefall
            look = 0.0
            onset = None
            if prefall > thr:
                near = np.flatnonzero(~(seg_g < g_top - thr))
                onset = (int(near[-1]) + 1) if len(near) else 0
                look = (st - (i_lo + onset)) / fs
            row["lookahead_ms"] = 1000.0 * look
            depth = g_top - floors[k]
            if depth > 0.2:
                scan = g[i_lo + i_top:min(en, st + int(0.050 * fs)) + 1]
                for name, frac in (("fall_t10_ms", 0.1), ("fall_t50_ms", 0.5), ("fall_t90_ms", 0.9)):
                    j = _first_true(scan <= g_top - frac * depth)
                    row[name] = 1000.0 * (st - (i_lo + i_top + j)) / fs if j is not None else None
            if onset is not None and (i_hi - (i_lo + onset)) >= 2 * blind and prefall > 0.2:
                pts = np.linspace(i_lo + onset, i_hi, 11)
                vals = np.interp(pts, np.arange(len(g)), np.nan_to_num(g, nan=g_top))
                row["fall_shape"] = [round(float((g_top - v) / prefall), 4) for v in vals]

        # hold and recovery of the bed
        if gap_after >= int(0.100 * fs):
            if k + 1 < len(marks):
                nguard = int(min(LOOKAHEAD_MAX_S * fs, 0.6 * (next_start - en)))
                w_end = next_start - nguard
            else:
                w_end = n - fade
            i0 = en + blind
            dfc = g_pre - g[i0:w_end]
            t = (np.arange(i0, w_end) - en) / fs
            if len(dfc) > 10 and np.any(np.isfinite(dfc)):
                d_end = float(np.nanmean(dfc[:max(2, blind // 8)]))
                row["deficit_end_db"] = d_end
                row["window_ms"] = 1000.0 * (w_end - en) / fs
                row["deficit_final_db"] = float(np.nanmean(dfc[-max(2, blind // 2):]))
                if d_end >= 0.1:
                    j = _first_true(dfc < d_end - max(0.1, 4.0 * pre_sd))
                    if j is not None and j <= blind // 4:  # already rising when the trace can first see it
                        j = 0
                        row["upper_bounds"].append("hold_01db_ms")
                    row["hold_01db_ms"] = 1000.0 * float(t[j]) if j is not None else None
                times, bounds = _recovery_times(t, dfc, g_pre - floors[k])
                row.update(times)
                row["upper_bounds"] += bounds
                row.update(fit_recovery(t, dfc))
                windows[k] = (i0, w_end)
        rows.append(row)

    step = max(1, int(round(min(per / 4.0, 0.001 * fs))))
    out = {
        "carrier_hz": f0,
        "time_resolution_ms": dsp.kernel_rise_ms(fs, kernel),
        "blind_ms": 1000.0 * blind / fs,
        "rest_gain_db": rest,
        "bursts": rows,
        "traces": {"gain": _trace(g, fs, step)},
    }

    iso = [i for i, m in enumerate(marks) if m.get("isolated")]
    if iso and iso[0] > 1:
        last = iso[0] - 1
        train = rows[:iso[0]]
        gaps = []
        for i in range(last):
            ga = marks[i]["start"] + marks[i]["length"]
            gb = marks[i + 1]["start"]
            third = (gb - ga) // 3
            gaps.append(med(ga + third, gb - third))

        def pick(k: int) -> dict:
            r = rows[k]
            d = {"deficit_end_db": None, "hold_01db_ms": r["hold_01db_ms"], "recover_3db_ms": None,
                 "recover_1db_ms": None, "recover_01db_ms": None, "upper_bounds": []}
            if k in windows:
                i0, i1 = windows[k]
                dfc = rest - g[i0:i1]
                d["deficit_end_db"] = float(np.nanmean(dfc[:max(2, blind // 8)]))
                times, bounds = _recovery_times((np.arange(i0, i1) - (marks[k]["start"] + marks[k]["length"])) / fs,
                                                dfc, rest - floors[k])
                d.update(times)
                d["upper_bounds"] = bounds + (["hold_01db_ms"] if "hold_01db_ms" in r["upper_bounds"] else [])
            d["tau_ms"] = r["fit1"]["tau_ms"] if r["fit1"] else None
            d["fit_hold_ms"] = r["fit1"]["hold_ms"] if r["fit1"] else None
            d["fit_hold_upper_bound"] = r["fit1"]["hold_upper_bound"] if r["fit1"] else None
            return d

        def ratio(p, q):
            return float(p / q) if p is not None and q is not None and q > 0 else None

        at, ai = pick(last), pick(iso[0])
        out["dense"] = {
            "train_gr_peak_db": [r["gr_peak_db"] for r in train],
            "train_bed_gain_db": gaps,
            "train_bed_gain_min_db": float(np.nanmin(gaps)) if len(gaps) else None,
            "after_train": at,
            "after_isolated": ai,
            "recover_1db_ratio": ratio(at["recover_1db_ms"], ai["recover_1db_ms"]),
            "recover_01db_ratio": ratio(at["recover_01db_ms"], ai["recover_01db_ms"]),
            "tau_ratio": ratio(at["tau_ms"], ai["tau_ms"]),
        }
    return out


# ---------------------------------------------------------------------------------------
# probe (band split)
# ---------------------------------------------------------------------------------------

def measure_probe(x: np.ndarray, y: np.ndarray, fs: float, seg: dict, guard_s: float = 0.025) -> dict:
    """Loud tone plus a quiet probe stepped in frequency (kind "probe"): where the bands split.

    The loud tone forces a steady gain reduction in the band it lives in. The
    probe is 40 dB quieter and shows how much of that reduction reaches each
    probe frequency.

    Each probe step is fitted over its steady part (25 ms cut at both ends, which
    removes the probe's fades) with Blackman-Harris weighting. The probe, the
    loud tone, and every harmonic or intermodulation product (k * loud,
    |probe +- m * loud|, m up to 4) within 8/T Hz of either are fitted jointly,
    so they cannot leak into the probe reading; everything further away is
    rejected by the window (more than 90 dB).

    probes: one entry per probe frequency
      freq_hz
      gain_db        level change of the probe between dry and render
      loud_gain_db   gain of the loud tone during the same step
      band_share     (1 - probe gain) / (1 - loud gain) with linear gains: 1 when the probe is
                     reduced as much as the loud tone (same band), 0 when it is untouched; for
                     complementary bands this is the response of the reduced band's filter at
                     the probe frequency. None when the loud tone is reduced by less than 0.5 dB.
    Summary:
      loud_freq_hz, loud_gain_db (median)
      split_hz           frequency above the loud tone where band_share crosses 0.5, interpolated
                         on a log frequency axis between the two probes either side
      split_between_hz   those two probe frequencies (the split is only known to lie between them)
      split_below_hz     the same crossing below the loud tone, if there are probes down there
    """
    fl = float(seg["loud_freq"])
    g_n = int(round(guard_s * fs))
    rows = []
    for p in seg["probes"]:
        fp = float(p["freq"])
        a = seg["start"] + p["start"] + g_n
        b = seg["start"] + p["start"] + p["length"] - g_n
        res = fs / (b - a)
        cands = {round(k * fl, 6) for k in range(1, int(0.49 * fs / fl) + 1)}
        cands |= {round(abs(fp + sgn * m * fl), 6) for m in range(1, 5) for sgn in (-1, 1)}
        freqs = [fp, fl]
        for c in sorted(cands):
            if c <= 0.0 or c >= 0.49 * fs:
                continue
            if min(abs(c - fp), abs(c - fl)) > 8.0 * res:
                continue
            if min(abs(c - q) for q in freqs) < 1.5 * res:
                continue
            freqs.append(c)
        cx = dsp.tone_fit(x[a:b, 0], fs, freqs)
        cy = dsp.tone_fit(y[a:b, 0], fs, freqs)
        gp = abs(cy[0]) / max(abs(cx[0]), 1e-30)
        gl = abs(cy[1]) / max(abs(cx[1]), 1e-30)
        share = float((1.0 - gp) / (1.0 - gl)) if db(gl) < -0.5 else None
        rows.append({"freq_hz": fp, "gain_db": _f(db(gp)), "loud_gain_db": _f(db(gl)), "band_share": share})

    def crossing(pts: list[tuple[float, float]]):
        for (fa, sa), (fb, sb) in zip(pts[:-1], pts[1:]):
            if (sa - 0.5) * (sb - 0.5) <= 0.0 and sa != sb:
                u = (0.5 - sa) / (sb - sa)
                return float(np.exp(np.log(fa) + u * (np.log(fb) - np.log(fa)))), [min(fa, fb), max(fa, fb)]
        return None, None

    known = sorted((r["freq_hz"], r["band_share"]) for r in rows if r["band_share"] is not None)
    above = [(fl, 1.0)] + [pt for pt in known if pt[0] > fl]
    below = [(fl, 1.0)] + [pt for pt in reversed(known) if pt[0] < fl]
    split, between = crossing(above)
    split_lo, _ = crossing(below)
    return {
        "loud_freq_hz": fl,
        "loud_gain_db": float(np.median([r["loud_gain_db"] for r in rows])),
        "probes": rows,
        "split_hz": split,
        "split_between_hz": between,
        "split_below_hz": split_lo,
    }


# ---------------------------------------------------------------------------------------
# level step
# ---------------------------------------------------------------------------------------

def measure_level_step(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Noise or chord with a level step up and back down (kind "level_step").

    The short-time gain is the RMS level of the output against the input in
    10 ms frames, 5 ms apart.

      gain_before_db, gain_during_db, gain_after_db
                        mean gain (energy ratio) over the second half of each part, leaving
                        out the last 30 ms before a step
      sd_before_db ...  how much the 10 ms gain wanders there (standard deviation)
      settle_up_ms      time after the step up at which the gain comes within tolerance of
                        gain_during_db and then stays there for at least 50 ms (10 frames);
                        tolerance is 0.5 dB or 3 standard deviations of the steady part,
                        whichever is larger (settle_tol_up_db). The 50 ms run, rather than
                        "never leaves again", keeps a chance excursion of the noise late in
                        the part from reading as a slow settle. None when it never settles.
      settle_down_ms    the same after the step down, against gain_after_db
      release_tau_ms    one-exponential fit of the gain after the step down (None if the gain
                        does not move), release_fit_err_db its RMS error
      step_up_ms, step_down_ms   where the two steps are, from the start of the segment
      distortion_before_db, distortion_during_db, distortion_after_db
                        energy of the output that is not a scaled copy of the input, frame
                        by frame: each 10 ms frame gets its own best-fit gain, what is left is
                        summed and given relative to the output energy. A slow gain change
                        leaves almost nothing; clipping, fast gain modulation and band-dependent
                        gain all count.
      traces.gain       the short-time gain over the segment
    """
    s = seg["start"]
    n1, n2, n3 = (int(v) for v in seg["lengths"])
    total = n1 + n2 + n3
    xs, ys = x[s:s + total], y[s:s + total]
    frame, hop = int(round(0.010 * fs)), int(round(0.005 * fs))
    t, g, _valid = dsp.short_time_gain(xs, ys, fs, 0.010, 0.005)
    tail = int(round(0.030 * fs))

    def steady(a: int, b: int):
        lo, hi = a + (b - a) // 2, b - tail
        ex, ey = np.sum(xs[lo:hi] ** 2), np.sum(ys[lo:hi] ** 2)
        sel = (t * fs >= lo + frame / 2) & (t * fs <= hi - frame / 2)
        return _f(db10(ey / max(ex, 1e-30))), float(np.nanstd(g[sel])) if np.any(sel) else 0.0

    g1, sd1 = steady(0, n1)
    g2, sd2 = steady(n1, n1 + n2)
    g3, sd3 = steady(n1 + n2, total - int(round(FADE_S * fs)))

    run = 10  # frames (50 ms) the gain must stay inside the tolerance

    def settle(step_at: int, end_at: int, target: float, sd: float):
        tol = max(0.5, 3.0 * sd)
        sel = (t * fs >= step_at) & (t * fs <= end_at - tail)
        tt, gg = t[sel] - step_at / fs, g[sel]
        inside = np.abs(np.nan_to_num(gg, nan=target) - target) <= tol
        if len(inside) < run:
            return None, tol
        held = np.convolve(inside.astype(np.int64), np.ones(run, dtype=np.int64), mode="valid") == run
        j = _first_true(held)
        if j is None:
            return None, tol
        return (0.0 if j == 0 else 1000.0 * float(tt[j])), tol

    up, tol_up = settle(n1, n1 + n2, g2, sd2)
    down, tol_down = settle(n1 + n2, total - int(round(FADE_S * fs)), g3, sd3)

    sel = (t * fs >= n1 + n2 + frame / 2) & (t * fs <= total - int(round(FADE_S * fs)) - frame)
    fit = fit_recovery(t[sel] - (n1 + n2) / fs, g3 - g[sel])
    tau = fit["fit1"]["tau_ms"] if fit["fit1"] else None
    tau_err = fit["fit1"]["rms_err_db"] if fit["fit1"] else None

    def distortion(a: int, b: int) -> float:
        lo, hi = a + frame, b - tail
        k = (hi - lo) // frame
        if k <= 0:
            return dsp.DB_FLOOR
        xf = xs[lo:lo + k * frame].reshape(k, -1)
        yf = ys[lo:lo + k * frame].reshape(k, -1)
        gain = np.sum(xf * yf, axis=1) / np.maximum(np.sum(xf * xf, axis=1), 1e-30)
        resid = yf - gain[:, None] * xf
        return _f(db10(np.sum(resid ** 2) / max(np.sum(yf ** 2), 1e-30)))

    return {
        "source": seg.get("source"),
        "step_up_ms": 1000.0 * n1 / fs, "step_down_ms": 1000.0 * (n1 + n2) / fs,
        "gain_before_db": g1, "gain_during_db": g2, "gain_after_db": g3,
        "sd_before_db": sd1, "sd_during_db": sd2, "sd_after_db": sd3,
        "settle_up_ms": up, "settle_tol_up_db": tol_up,
        "settle_down_ms": down, "settle_tol_down_db": tol_down,
        "release_tau_ms": tau, "release_fit_err_db": tau_err,
        "distortion_before_db": distortion(0, n1),
        "distortion_during_db": distortion(n1, n1 + n2),
        "distortion_after_db": distortion(n1 + n2, total - int(round(FADE_S * fs))),
        "traces": {"gain": {"t0_ms": 1000.0 * float(t[0]), "dt_ms": 1000.0 * hop / fs,
                            "db": [None if not np.isfinite(v) else round(float(v), 3) for v in g]}},
    }


# ---------------------------------------------------------------------------------------
# quiet tones next to low bursts (cross-band, stereo)
# ---------------------------------------------------------------------------------------

def _quiet_tone(xs: np.ndarray, ys: np.ndarray, fs: float, freq: float, burst_freq: float, marks: list[dict],
                n: int, off: int) -> dict:
    """Level of one steady quiet tone over time and its dip at each burst (see measure_cross_band)."""
    kernel = dsp.demod_kernel(fs, burst_freq)
    half = len(kernel) // 2
    g_all, _ = gain_trace(xs, ys, fs, freq, None, null_freq=burst_freq)
    g = g_all[off:off + n]
    fade = int(round(FADE_S * fs)) + half
    first = marks[0]["start"]
    guard = int(min(LOOKAHEAD_MAX_S * fs, 0.5 * (first - fade)))
    pre = g[fade:max(first - guard, fade + 1)]
    rest = float(np.nanmedian(pre)) if np.any(np.isfinite(pre)) else float("nan")
    rows = []
    for k, m in enumerate(marks):
        st, en = m["start"], m["start"] + m["length"]
        nxt = marks[k + 1]["start"] if k + 1 < len(marks) else n - fade
        around = g[max(st - half, 0):min(en + half, n)]
        inside = g[st + half:en - half] if en - st > 2 * half else g[(st + en) // 2:(st + en) // 2 + 1]
        after = rest - g[en:nxt]
        over = np.flatnonzero(np.nan_to_num(after, nan=0.0) > 1.0)
        if len(over) == 0:
            rec = 0.0
        elif over[-1] >= len(after) - 2:
            rec = None
        else:
            rec = 1000.0 * (int(over[-1]) + 1) / fs
        rows.append({
            "start_ms": 1000.0 * st / fs, "length_ms": 1000.0 * (en - st) / fs,
            "dip_max_db": float(rest - np.nanmin(around)) if np.any(np.isfinite(around)) else None,
            "dip_mean_db": float(rest - np.nanmean(inside)) if np.any(np.isfinite(inside)) else None,
            "recover_1db_ms": rec,
        })
    means = [r["dip_mean_db"] for r in rows if r["dip_mean_db"] is not None]
    step = max(1, int(round(0.001 * fs)))
    return {
        "freq_hz": float(freq),
        "rest_gain_db": rest,
        "dip_mean_db": float(np.mean(means)) if means else None,
        "dip_max_db": float(np.max([r["dip_max_db"] for r in rows if r["dip_max_db"] is not None] or [np.nan])),
        "bursts": rows,
        "time_resolution_ms": dsp.kernel_rise_ms(fs, kernel),
        "_trace": _trace(g, fs, step),
    }


def _burst_tone_gains(x1: np.ndarray, y1: np.ndarray, fs: float, freq: float, seg: dict) -> list[dict]:
    """Gain of the burst tone itself in each burst: fundamental level and sample peak."""
    per = int(round(fs / freq))
    rows = []
    for m in seg["bursts"]:
        st, en = seg["start"] + m["start"], seg["start"] + m["start"] + m["length"]
        a, b = (st + per, en - per) if en - st >= 4 * per else (st, en)
        cx = dsp.tone_fit(x1[a:b], fs, [freq])
        cy = dsp.tone_fit(y1[a:b], fs, [freq])
        rows.append({
            "start_ms": 1000.0 * m["start"] / fs, "length_ms": 1000.0 * m["length"] / fs,
            "gain_db": _f(db(abs(cy[0])) - db(abs(cx[0]))),
            "gain_peak_db": _f(db(dsp.peak(y1[st:en])) - db(dsp.peak(x1[st:en]))),
        })
    return rows


def measure_cross_band(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Loud low bursts over a quiet high tone in the same channel (kind "cross_band").

    Does reducing the low tone pull the high tone down too? The level of the
    quiet tone is followed with a narrow-band detector: demodulation at its
    frequency, smoothed with a Hann window of two periods of the BURST tone,
    which nulls every harmonic of the burst (they sit at multiples of the burst
    frequency away from the quiet tone). Time resolution 0.96 burst periods
    (16 ms for 60 Hz bursts).

    channels: one entry per channel ("L", "R"), each with
      burst_gain_db       gain of the burst tone's fundamental, mean over the bursts
      burst_gain_peak_db  the same from sample peaks
      tones: one entry per quiet tone
        freq_hz, rest_gain_db (gain before the first burst)
        dip_mean_db   how far the tone is under rest_gain_db during a burst (mean over the
                      inner part of each burst, then over bursts); 0 = untouched
        dip_max_db    deepest point from one kernel half-width before a burst to one after
        bursts        per burst: start_ms, length_ms, dip_max_db, dip_mean_db, recover_1db_ms (time after the burst
                      end from which the tone stays within 1 dB of rest; None if not before
                      the next burst)
        coupling      dip_mean_db divided by the burst tone's own reduction (dB over dB):
                      1 = the quiet tone gets the full reduction, 0 = none
    traces: gain of each quiet tone, named "<channel>_<freq>Hz"
    """
    s, n = seg["start"], seg["length"]
    fb = float(seg["burst_freq"])
    pad = int(round(4 * fs / fb))
    a, b = max(s - pad, 0), min(s + n + pad, len(x))
    channels, traces = {}, {}
    for ch, name in enumerate(("L", "R")[:x.shape[1]]):
        bg = _burst_tone_gains(x[:, ch], y[:, ch], fs, fb, seg)
        tone = _quiet_tone(x[a:b, ch], y[a:b, ch], fs, float(seg["bed_freq"]), fb, seg["bursts"], n, s - a)
        traces[f"{name}_{int(round(tone['freq_hz']))}Hz"] = tone.pop("_trace")
        red = -float(np.mean([r["gain_db"] for r in bg]))
        tone["coupling"] = float(tone["dip_mean_db"] / red) if tone["dip_mean_db"] is not None and red > 0.5 else None
        channels[name] = {
            "burst_gain_db": float(np.mean([r["gain_db"] for r in bg])),
            "burst_gain_peak_db": float(np.mean([r["gain_peak_db"] for r in bg])),
            "tones": [tone],
        }
    return {"burst_freq_hz": fb, "channels": channels, "traces": traces}


def measure_stereo(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Loud low bursts on the left only, quiet tones on the right only (kind "stereo"): linking.

    Linked channels share one gain, so the right-hand tones dip when the left
    bursts are reduced. Independent channels leave them alone. Same detector as
    `measure_cross_band`.

      left.burst_gain_db, left.burst_gain_peak_db   gain of the left burst tone (mean over bursts)
      left.bursts          the two per burst
      right.tones          per quiet tone: freq_hz, rest_gain_db, dip_mean_db, dip_max_db, bursts,
                           and link = dip_mean_db / left reduction (dB over dB):
                           1 = fully linked, 0 = independent
      link_min, link_max   smallest and largest link over the quiet tones (they differ when
                           linking depends on the band)
      crosstalk_db         level of the burst tone in the right output against the left input,
                           inside the bursts (the right input has none: about -100 dB or lower
                           for a clean render). Above -40 dB the render's channels are swapped or
                           mixed; the links are then None and "problems" says so.
      traces               gain of each right-hand tone, named "R_<freq>Hz"
    """
    s, n = seg["start"], seg["length"]
    fb = float(seg["left_burst_freq"])
    pad = int(round(4 * fs / fb))
    a, b = max(s - pad, 0), min(s + n + pad, len(x))
    bg = _burst_tone_gains(x[:, 0], y[:, 0], fs, fb, seg)
    red = -float(np.mean([r["gain_db"] for r in bg]))
    per = int(round(fs / fb))
    fit_f = [fb] + [float(f) for f in seg["right_freqs"]]
    xt = []
    for m in seg["bursts"]:
        st, en = s + m["start"] + per, s + m["start"] + m["length"] - per
        if en - st < 2 * per:
            continue
        cl = dsp.tone_fit(x[st:en, 0], fs, fit_f)[0]
        cr = dsp.tone_fit(y[st:en, 1], fs, fit_f)[0]
        xt.append(abs(cr) / max(abs(cl), 1e-30))
    crosstalk = float(db(max(xt))) if xt else None
    problems = []
    mixed = crosstalk is not None and crosstalk > -40.0
    if mixed:
        problems.append(f"the left bursts are in the right output too ({crosstalk:+.1f} dB against the left input): "
                        "the render's channels are swapped or mixed, stereo linking was not measured")
    tones, traces = [], {}
    for fq in seg["right_freqs"]:
        tone = _quiet_tone(x[a:b, 1], y[a:b, 1], fs, float(fq), fb, seg["bursts"], n, s - a)
        traces[f"R_{int(round(fq))}Hz"] = tone.pop("_trace")
        tone["link"] = (float(tone["dip_mean_db"] / red)
                        if tone["dip_mean_db"] is not None and red > 0.5 and not mixed else None)
        tones.append(tone)
    links = [t["link"] for t in tones if t["link"] is not None]
    return {
        "problems": problems,
        "crosstalk_db": crosstalk,
        "burst_freq_hz": fb,
        "left": {
            "burst_gain_db": float(np.mean([r["gain_db"] for r in bg])),
            "burst_gain_peak_db": float(np.mean([r["gain_peak_db"] for r in bg])),
            "bursts": bg,
        },
        "right": {"tones": tones},
        "link_min": float(min(links)) if links else None,
        "link_max": float(max(links)) if links else None,
        "traces": traces,
    }


# ---------------------------------------------------------------------------------------
# peaks: inter-sample tone and hot tone
# ---------------------------------------------------------------------------------------

def measure_tone(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Steady tone (kinds "isp" and "tone"): peaks and the gain applied.

    "isp" is a tone at fs/4 whose samples miss the crests: its sample peak is
    under the ceiling and its true peak is 3 dB higher. A sample-peak limiter
    leaves it alone; a true-peak limiter turns it down.

      in_peak_db, in_true_peak_db           input sample peak and 16x true peak
      out_peak_db                           largest output sample in the segment
      out_true_peak_4x_db, out_true_peak_16x_db   true peak by 4x and 16x band-limited resampling
      gain_db        gain of the fundamental over the steady part (first 40 ms and last
                     15 ms left out)
      out_peak_steady_db, out_true_peak_steady_db   peaks of that steady part (the difference to
                     the values above is overshoot at the start)
      thd_db         harmonics below 0.47 fs against the fundamental, steady part
    """
    s, n = seg["start"], seg["length"]
    f0 = float(seg["freq"])
    pad = 256
    xin = x[max(s - pad, 0):s + n + pad, 0]
    yout = y[max(s - pad, 0):s + n + pad, 0]
    a, b = s + int(round(0.040 * fs)), s + n - int(round(0.015 * fs))
    freqs = f0 * np.arange(1, max(1, int(0.47 * fs / f0)) + 1)
    cx = dsp.tone_fit(x[a:b, 0], fs, freqs)
    cy = dsp.tone_fit(y[a:b, 0], fs, freqs)
    ys = y[a - pad:b + pad, 0]
    os16 = dsp.oversample(ys, 16)[16 * pad:-16 * pad]
    return {
        "freq_hz": f0,
        "in_peak_db": _f(db(dsp.peak(xin))),
        "in_true_peak_db": _f(db(dsp.true_peak(xin, 16))),
        "out_peak_db": _f(db(dsp.peak(yout))),
        "out_true_peak_4x_db": _f(db(dsp.true_peak(yout, 4))),
        "out_true_peak_16x_db": _f(db(dsp.true_peak(yout, 16))),
        "gain_db": _f(db(abs(cy[0])) - db(abs(cx[0]))),
        "out_peak_steady_db": _f(db(dsp.peak(y[a:b, 0]))),
        "out_true_peak_steady_db": _f(db(max(dsp.peak(os16), dsp.peak(y[a:b, 0])))),
        "thd_db": _f(db(np.sqrt(np.sum(np.abs(cy[1:]) ** 2)) / max(abs(cy[0]), 1e-30))) if len(freqs) > 1 else dsp.DB_FLOOR,
    }


# ---------------------------------------------------------------------------------------
# mix
# ---------------------------------------------------------------------------------------

def measure_mix(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Synthetic mix (kind "mix"): what the limiter does to programme material.

      loudness_in_lufs, loudness_out_lufs   integrated loudness (BS.1770-4, gated, K-weighted)
                         in the limiter's domain: add the makeup gain for the loudness of the file
      loudness_gain_lu   out minus in
      in_peak_db, out_peak_db               sample peaks
      in_true_peak_db, out_true_peak_db     4x true peaks
      crest_in_db, crest_out_db             sample peak over RMS
      plr_out_db         output true peak minus output loudness
      spectrum: per octave band (31.5 Hz to 16 kHz) "hz" and "diff_db", the long-term level
                         of the output against the input in that band
      spectrum_tilt_db   diff at 8 kHz and above minus diff at 125 Hz and below (mean of bands)
      gain_mean_db, gain_min_db   mean and lowest 10 ms gain
      traces.gain        10 ms RMS gain, 5 ms apart
    """
    s, n = seg["start"], seg["length"]
    xs, ys = x[s:s + n], y[s:s + n]
    li, lo = dsp.loudness_integrated(xs, fs), dsp.loudness_integrated(ys, fs)
    pin, pout = dsp.peak(xs), dsp.peak(ys)
    tp_in, tp_out = dsp.true_peak(xs, 4), dsp.true_peak(ys, 4)
    centres = [c for c in dsp.OCTAVE_CENTRES if c * np.sqrt(0.5) < 0.5 * fs]
    bx, by = dsp.octave_band_power(xs, fs, centres), dsp.octave_band_power(ys, fs, centres)
    diff = db10(by / np.maximum(bx, 1e-30))
    t, g, _ = dsp.short_time_gain(xs, ys, fs, 0.010, 0.005)
    hi = [d for c, d in zip(centres, diff) if c >= 8000.0]
    lw = [d for c, d in zip(centres, diff) if c <= 125.0]
    return {
        "loudness_in_lufs": li,
        "loudness_out_lufs": lo,
        "loudness_gain_lu": lo - li,
        "in_peak_db": _f(db(pin)), "out_peak_db": _f(db(pout)),
        "in_true_peak_db": _f(db(tp_in)), "out_true_peak_db": _f(db(tp_out)),
        "crest_in_db": _f(db(pin) - db(dsp.rms(xs))),
        "crest_out_db": _f(db(pout) - db(dsp.rms(ys))),
        "plr_out_db": _f(db(tp_out) - lo),
        "spectrum": [{"hz": c, "diff_db": float(d)} for c, d in zip(centres, diff)],
        "spectrum_tilt_db": float(np.mean(hi) - np.mean(lw)) if hi and lw else None,
        "gain_mean_db": float(np.nanmean(g)),
        "gain_min_db": float(np.nanmin(g)),
        "traces": {"gain": {"t0_ms": 1000.0 * float(t[0]), "dt_ms": 5.0,
                            "db": [None if not np.isfinite(v) else round(float(v), 3) for v in g]}},
    }


# ---------------------------------------------------------------------------------------
# everything
# ---------------------------------------------------------------------------------------

KIND_FUNCS = {
    "impulse": measure_impulse,
    "sweep": measure_sweep,
    "steps": measure_steps,
    "ramp": measure_ramp,
    "bursts": measure_bursts,
    "probe": measure_probe,
    "level_step": measure_level_step,
    "cross_band": measure_cross_band,
    "stereo": measure_stereo,
    "isp": measure_tone,
    "tone": measure_tone,
    "mix": measure_mix,
}


def measure_segment(x: np.ndarray, y: np.ndarray, fs: float, seg: dict) -> dict:
    """Run the measurement that belongs to the segment's kind; adds "kind" to the result."""
    out = {"kind": seg["kind"]}
    out.update(KIND_FUNCS[seg["kind"]](x, y, fs, seg))
    return out


def measure_all(dry: np.ndarray, render_aligned: np.ndarray, manifest: Manifest, ceiling_db: float = -0.1,
                gain_db: float = 0.0, only: list[str] | None = None) -> dict:
    """Every measurement for one render.

    `render_aligned` is the render after `align.apply_alignment`. `ceiling_db`
    is the limiter's output ceiling in dBFS and `gain_db` its input gain (0 for
    the standard renders): both are removed first.

    Returns {"sample_rate", "ceiling_db", "gain_db", "makeup_db", "segments": {name: result}}.
    Segments of a kind this module does not know are skipped. `only` limits the
    work to the named segments.
    """
    fs = manifest.fs
    x, y, makeup = to_limiter_domain(dry, render_aligned, ceiling_db, manifest.threshold_db - gain_db)
    segs = {}
    for seg in manifest.segments:
        if seg["kind"] not in KIND_FUNCS or (only is not None and seg["name"] not in only):
            continue
        segs[seg["name"]] = measure_segment(x, y, fs, seg)
    return {"sample_rate": fs, "ceiling_db": float(ceiling_db), "gain_db": float(gain_db),
            "makeup_db": makeup, "segments": segs}
