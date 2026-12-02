"""Delay and polarity of a render against the dry test signal.

The delay is positive when the render is late (the usual case: plug-in latency
that the host did not compensate). It is measured three times:

  start   cross-correlation of the opening sync impulse and the low-level sweep
  end     cross-correlation of the closing sync impulse
  sub     the fraction of a sample left over, from the phase slope of the
          cross-spectrum (dry against render) around each of the two

A render whose delay differs between start and end was resampled or
time-stretched and cannot be analysed.
"""
from __future__ import annotations

import numpy as np
from scipy import signal

from . import dsp
from .io import Manifest


def _mono(x: np.ndarray) -> np.ndarray:
    return x if x.ndim == 1 else np.mean(x, axis=1)


def _take(x: np.ndarray, a: int, b: int) -> np.ndarray:
    """x[a:b] with zeros where the range leaves the array."""
    out = np.zeros(b - a)
    lo, hi = max(a, 0), min(b, len(x))
    if hi > lo:
        out[lo - a:hi - a] = x[lo:hi]
    return out


def _chans(x: np.ndarray) -> np.ndarray:
    return x if x.ndim == 2 else x[:, None]


def local_delay(dry: np.ndarray, render: np.ndarray, start: int, length: int, lag_lo: int, lag_hi: int) -> dict:
    """Whole-sample delay of `render` against dry[start:start+length], searched over lags lag_lo..lag_hi.

    Mono (n,) or frames x channels. Each channel is correlated with its own dry
    channel (a one-channel render against the dry mid), and the magnitudes are
    added, so a channel with inverted polarity does not cancel the other.
    Returns the lag with the largest summed |cross-correlation|, the polarity of
    each channel there (`polarity_per_channel`), `polarity` (+1, or -1 when every
    channel is inverted) and `corr`, the match normalised to 0..1 (1 = the render
    window is a scaled copy of the dry block, channel by channel).
    """
    d2, r2 = _chans(dry), _chans(render)
    if r2.shape[1] != d2.shape[1]:
        d2 = np.mean(d2, axis=1, keepdims=True)
        if r2.shape[1] != 1:
            r2 = np.mean(r2, axis=1, keepdims=True)
    cs, e_ref, sigs = [], 0.0, []
    for ch in range(r2.shape[1]):
        ref = _take(d2[:, ch], start, start + length)
        sig = _take(r2[:, ch], start + lag_lo, start + length + lag_hi)
        cs.append(signal.correlate(sig, ref, mode="valid", method="fft"))
        e_ref += float(np.sum(ref * ref))
        sigs.append(sig)
    total = np.sum(np.abs(np.array(cs)), axis=0)
    k = int(np.argmax(total))
    e_sig = float(sum(np.sum(sg[k:k + length] ** 2) for sg in sigs))
    corr = float(total[k]) / np.sqrt(e_ref * e_sig) if e_ref > 0.0 and e_sig > 0.0 else 0.0
    pols = [1 if c[k] >= 0.0 else -1 for c in cs]
    return {"lag": lag_lo + k, "polarity": -1 if all(p < 0 for p in pols) else 1,
            "polarity_per_channel": pols, "corr": float(corr)}


def _mono_fixed(render: np.ndarray, pols) -> np.ndarray:
    """Mean of the channels after undoing each channel's polarity."""
    r2 = _chans(render)
    return np.mean(r2 * np.asarray(pols, dtype=np.float64)[None, :r2.shape[1]], axis=1)


def subsample_delay(ref: np.ndarray, sig: np.ndarray, fs: float, f_lo: float = 200.0, f_hi: float | None = None) -> float:
    """Delay of `sig` against `ref` in samples, for blocks that are already aligned to the nearest sample.

    Fits a straight line through the phase of the cross-spectrum between f_lo and
    f_hi (default 0.4 fs), weighted by the cross-spectrum magnitude. Exact for a
    pure delay of up to +-1.2 samples; for anything else it is the weighted mean
    phase delay.
    """
    f_hi = 0.4 * fs if f_hi is None else f_hi
    n = len(ref)
    w = signal.windows.hann(n, sym=False)
    cross = np.fft.rfft(sig * w) * np.conj(np.fft.rfft(ref * w))
    f = np.fft.rfftfreq(n, 1.0 / fs)
    sel = (f >= f_lo) & (f <= f_hi)
    wgt = np.abs(cross[sel])
    if not np.any(wgt > 0.0):
        return 0.0
    ph = np.angle(cross[sel])
    slope = np.sum(wgt * f[sel] * ph) / np.sum(wgt * f[sel] ** 2)
    return float(-slope * fs / (2.0 * np.pi))


def find_delay(dry: np.ndarray, render: np.ndarray, manifest: Manifest,
               max_delay_s: float = 2.0, max_advance_s: float = 0.25) -> dict:
    """Measure the delay and polarity of a render.

    Returns a dict:
      delay_samples   whole-sample delay used for alignment (from the opening block)
      delay_ms        the same in milliseconds
      subsample       fraction of a sample on top of delay_samples (opening block)
      polarity        +1, or -1 when every channel is inverted
      polarity_per_channel   +1 or -1 per channel of the render (alignment undoes each)
      corr            0..1 quality of the opening match (below 0.5: do not trust the delay)
      delay_start     delay at the opening sync impulse, samples, with fraction
      delay_end       delay at the closing sync impulse, samples, with fraction
      drift_samples   delay_end - delay_start (0 for a clean render)
      drift_ppm       the same as parts per million of the time between the impulses
      ok / problems   plain-language list of what is wrong, empty when fine
    """
    fs = manifest.fs
    impulses = manifest.by_kind("impulse")
    sweeps = manifest.by_kind("sweep")
    if impulses:
        b0 = impulses[0]["start"] - 64
        b1 = (sweeps[0]["start"] + sweeps[0]["length"]) if sweeps else impulses[0]["start"] + impulses[0]["length"]
    else:
        b0, b1 = 0, min(len(dry), 5 * fs)
    lo, hi = -int(max_advance_s * fs), int(max_delay_s * fs)
    main = local_delay(dry, render, b0, b1 - b0, lo, hi)
    lag, pol, pol_ch = main["lag"], main["polarity"], main["polarity_per_channel"]
    dm, rm = _mono(dry), _mono_fixed(render, pol_ch)

    if sweeps:
        s0, s1 = sweeps[0]["start"], sweeps[0]["start"] + sweeps[0]["length"]
    else:
        s0, s1 = b0, b1
    sub = subsample_delay(_take(dm, s0, s1), _take(rm, s0 + lag, s1 + lag), fs)

    def at_impulse(seg: dict, search: int) -> float:
        p = seg["start"]
        loc = local_delay(dm, rm, p - 8, 16, lag - search, lag + search)
        k = loc["lag"]
        half = 128
        ref = _take(dm, p - half, p + half)
        sig = loc["polarity"] * _take(rm, p - half + k, p + half + k)
        return k + subsample_delay(ref, sig, fs, f_lo=0.02 * fs)

    problems = []
    delay_start = delay_end = float(lag) + sub
    if impulses:
        delay_start = at_impulse(impulses[0], 256)
    if len(impulses) > 1:
        delay_end = at_impulse(impulses[-1], int(0.25 * fs))
    drift = delay_end - delay_start
    span = (impulses[-1]["start"] - impulses[0]["start"]) if len(impulses) > 1 else 0
    if main["corr"] < 0.5:
        problems.append(f"weak match with the test signal (correlation {main['corr']:.2f}): wrong file, or the opening of the render is missing")
    if abs(drift) > 0.5:
        problems.append(f"delay changes by {drift:+.1f} samples between the start and the end: the render was resampled or time-stretched (turn warping off)")
    if abs(delay_start - lag) > 1.5:
        problems.append(f"the sync impulse sits {delay_start - lag:+.1f} samples away from the sweep: the render is not a plain delayed copy")
    if len(set(pol_ch)) > 1:
        problems.append("one channel is polarity-inverted against the other")
    return {
        "delay_samples": int(lag),
        "delay_ms": 1000.0 * lag / fs,
        "subsample": float(sub),
        "polarity": int(pol),
        "polarity_per_channel": pol_ch,
        "corr": main["corr"],
        "delay_start": float(delay_start),
        "delay_end": float(delay_end),
        "drift_samples": float(drift),
        "drift_ppm": float(1e6 * drift / span) if span else 0.0,
        "ok": not problems,
        "problems": problems,
    }


def apply_alignment(render: np.ndarray, delay: int, frames: int, polarity=1, channels: int = 2,
                    fraction: float = 0.0) -> np.ndarray:
    """The render moved earlier by `delay` + `fraction` samples, cut or zero-padded to `frames`, polarity undone.

    `polarity` is +1, -1 or one value per channel of the render. A mono render
    is copied to every channel. A non-zero `fraction` is removed with
    `dsp.fractional_shift` (band-limited, exact for a pure delay).
    """
    r = render if render.ndim == 2 else render[:, None]
    pol = np.atleast_1d(np.asarray(polarity, dtype=np.float64))
    r = r * (pol[None, :] if len(pol) == r.shape[1] else pol[0])
    if r.shape[1] == 1 and channels > 1:
        r = np.repeat(r, channels, axis=1)
    out = np.zeros((frames, r.shape[1]))
    lo, hi = max(delay, 0), min(delay + frames, len(r))
    if hi > lo:
        out[lo - delay:hi - delay] = r[lo:hi]
    if fraction:
        out = dsp.fractional_shift(out, -fraction)
    return out


FRACTION_MIN = 0.005  # sub-sample delays smaller than this are left in (their effect is below -50 dB at 10 kHz)


def align_render(dry: np.ndarray, render: np.ndarray, manifest: Manifest, **kw) -> tuple[np.ndarray, dict]:
    """find_delay + apply_alignment: returns (aligned render with the dry file's shape, alignment info).

    The fraction of a sample left after the whole-sample delay is removed too
    when it is at least FRACTION_MIN, so that every measurement that compares
    output and input sample by sample (impulse, distortion, null) sees the
    render in the dry file's time. info["subsample_removed"] says how much was
    removed (0 when nothing was). Sample peaks of the aligned render are then
    read off the re-timed waveform; true peaks do not change.
    """
    info = find_delay(dry, render, manifest, **kw)
    frac = info["subsample"] if abs(info["subsample"]) >= FRACTION_MIN else 0.0
    info["subsample_removed"] = float(frac)
    aligned = apply_alignment(render, info["delay_samples"], len(dry), info["polarity_per_channel"], dry.shape[1],
                              fraction=frac)
    return aligned, info


def check_dry(dry: np.ndarray, render: np.ndarray, manifest: Manifest) -> dict:
    """Is this "dry" render (the track without the limiter) the test signal itself?

    Returns the alignment info of `find_delay` plus:
      gain_error_db              best-fit gain of the render against the dry file, in dB (0 = unity)
      gain_error_db_per_channel
      residual_db                what is left after removing delay, polarity and that gain,
                                 relative to the dry file (-200 = identical; a clean float
                                 export is below -120, a 24-bit export about -140)
      side_match                 +1 normal stereo, -1 channels swapped, 0 summed to mono
      ok / problems

    Each fault is undone before the next one is measured, so one cause gives one
    complaint: a fraction-of-a-sample delay is shifted out and swapped channels
    are swapped back before the level is checked, and the level is not judged at
    all when the timing is broken (stretched or wrong file).
    """
    info = find_delay(dry, render, manifest)
    y = apply_alignment(render, info["delay_samples"], len(dry), info["polarity_per_channel"], dry.shape[1])
    problems = list(info["problems"])
    timing_ok = bool(info["ok"])
    if timing_ok and abs(info["subsample"]) > 0.02:
        problems.append(f"delayed by a fraction of a sample ({info['subsample']:+.3f}): the file was resampled or warped")
        y = dsp.fractional_shift(y, -info["subsample"])
    side_match = 1.0
    if dry.shape[1] == 2:
        sx = dry[:, 0] - dry[:, 1]
        sy = y[:, 0] - y[:, 1]
        es, e_y = float(np.dot(sx, sx)), float(np.sum(dry * y))
        g0 = e_y / max(float(np.sum(dry * dry)), 1e-30)
        side_match = float(np.dot(sx, sy) / es / max(abs(g0), 1e-12)) if es > 0.0 else 1.0
        if side_match < -0.5:
            problems.append("left and right are swapped")
            y = y[:, ::-1]
        elif side_match < 0.5:
            problems.append("the render is (partly) summed to mono")
    gains = []
    for ch in range(dry.shape[1]):
        e = float(np.dot(dry[:, ch], dry[:, ch]))
        gains.append(float(np.dot(dry[:, ch], y[:, ch]) / e) if e > 0.0 else 1.0)
    e_all = float(np.sum(dry * dry))
    g_all = float(np.sum(dry * y) / e_all) if e_all > 0.0 else 1.0
    res = y - g_all * dry
    residual_db = float(dsp.db10(np.sum(res * res) / max(e_all * g_all * g_all, 1e-30)))
    gain_db = float(dsp.db(g_all))
    if info["polarity"] < 0:
        problems.append("polarity is inverted")
    if timing_ok and abs(gain_db) > 0.01:
        problems.append(f"level is off by {gain_db:+.3f} dB: set clip gain, track volume and pan law to unity")
    if residual_db > -80.0 and not problems:
        problems.append(f"content differs from the test signal (residual {residual_db:.1f} dB): something on the track is processing the audio")
    out = dict(info)
    out.update({
        "gain_error_db": gain_db,
        "gain_error_db_per_channel": [float(dsp.db(g)) for g in gains],
        "residual_db": residual_db,
        "side_match": side_match,
        "ok": not problems,
        "problems": problems,
    })
    return out
