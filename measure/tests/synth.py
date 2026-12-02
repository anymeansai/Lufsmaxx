"""Synthetic "renders" with known behaviour.

Small reference processors written for the tests: each one has parameters
that the measurements must recover. They work offline on the whole file
(float64, frames x channels) and are not meant to sound good.

All of them take the dry test signal, treat 0 dBFS as the threshold and
return a render with the output ceiling applied and, optionally, delayed by
`latency` samples like a plug-in whose latency the host did not compensate.
"""
from __future__ import annotations

import numpy as np
from scipy import ndimage, signal

CEILING_DB = -0.1


def _lin(db: float) -> float:
    return float(10.0 ** (db / 20.0))


def delayed(y: np.ndarray, latency: int) -> np.ndarray:
    """`y` moved later by `latency` samples (the render gets that much longer)."""
    if latency <= 0:
        return y
    return np.concatenate([np.zeros((latency, y.shape[1])), y], axis=0)


def delay_gain(x: np.ndarray, latency: int, gain_db: float, polarity: int = 1) -> np.ndarray:
    """A plain delayed, scaled copy."""
    return delayed(polarity * _lin(gain_db) * x, latency)


def fractional_delay(x: np.ndarray, samples: float) -> np.ndarray:
    """Delay by any (also fractional) number of samples: a phase ramp on the whole-file spectrum."""
    n = len(x)
    m = int(2 ** np.ceil(np.log2(n + 4096)))
    f = np.fft.rfftfreq(m)
    out = np.fft.irfft(np.fft.rfft(x, m, axis=0) * np.exp(-2j * np.pi * f * samples)[:, None], m, axis=0)
    return out[:n]


def stretched(x: np.ndarray, ratio: float) -> np.ndarray:
    """Play the file `ratio` times slower (linear interpolation): what a warped clip does."""
    n = int(len(x) * ratio)
    pos = np.arange(n) / ratio
    return np.stack([np.interp(pos, np.arange(len(x)), x[:, c]) for c in range(x.shape[1])], axis=1)


def clipper(x: np.ndarray, latency: int = 0, ceiling_db: float = CEILING_DB) -> np.ndarray:
    """Memoryless hard clip at the threshold."""
    return delayed(np.clip(x, -1.0, 1.0) * _lin(ceiling_db), latency)


def _trailing_max(d: np.ndarray, hold: int) -> np.ndarray:
    """q[n] = max(d[n - hold .. n])."""
    if hold <= 0:
        return d.copy()
    hold += hold % 2
    padded = np.concatenate([np.zeros(hold), d])
    out = ndimage.maximum_filter1d(padded, size=hold + 1, mode="constant")
    return out[hold // 2: hold // 2 + len(d)]


def _release(q: np.ndarray, coeff: float) -> np.ndarray:
    """y[n] = max(q[n], coeff * y[n-1]), without a sample loop (maximum of decaying exponentials)."""
    if coeff <= 0.0:
        return q.copy()
    n = np.arange(len(q), dtype=np.float64)
    lc = np.log(coeff)
    with np.errstate(divide="ignore"):
        lq = np.log(q)
    return np.exp(n * lc + np.maximum.accumulate(lq - n * lc))


def reduction_db(demand_db: np.ndarray, fs: float, lookahead_s: float, hold_s: float, release_s: float) -> np.ndarray:
    """Gain reduction in dB (>= 0) for a demand in dB (>= 0), in the time frame of the audio.

    Three sharp phases, so each parameter can be read off the gain:
      look-ahead  the reduction rises in a straight line (in dB) over `lookahead_s`
                  and reaches the demand exactly when the peak arrives
      hold        it stays for `hold_s` after the last sample that needed it
      release     then decays exponentially (in dB) with time constant `release_s`
    The result is never below the demand (brick wall).
    """
    hold = int(round(hold_s * fs))
    look = int(round(lookahead_s * fs))
    q = _trailing_max(demand_db, hold)
    y = _release(q, float(np.exp(-1.0 / (release_s * fs))) if release_s > 0.0 else 0.0)
    y[y < 1e-9] = 0.0
    gr = y.copy()
    n = len(y)
    for k in range(1, look + 1):
        np.maximum(gr[:n - k], y[k:] * (1.0 - k / look), out=gr[:n - k])
    return gr


def lookahead_limiter(x: np.ndarray, fs: float, lookahead_s: float = 0.005, hold_s: float = 0.020,
                      release_s: float = 0.100, linked: bool = True, latency: int = 0,
                      ceiling_db: float = CEILING_DB) -> np.ndarray:
    """Wideband peak limiter with known look-ahead, hold and release (see `reduction_db`).

    linked: one gain for both channels, from the louder one. Otherwise each
    channel has its own.
    """
    with np.errstate(divide="ignore"):
        demand = np.maximum(20.0 * np.log10(np.abs(x)), 0.0)
    if linked:
        gr = reduction_db(np.max(demand, axis=1), fs, lookahead_s, hold_s, release_s)[:, None]
    else:
        gr = np.stack([reduction_db(demand[:, c], fs, lookahead_s, hold_s, release_s)
                       for c in range(x.shape[1])], axis=1)
    return delayed(x * 10.0 ** (-gr / 20.0) * _lin(ceiling_db), latency)


def two_band_limiter(x: np.ndarray, fs: float, split_hz: float, taps: int, hold_s: float = 0.050,
                     release_s: float = 0.100, latency: int = 0, ceiling_db: float = CEILING_DB) -> np.ndarray:
    """Two complementary linear-phase bands; only the LOW band is limited (to the threshold).

    The low band is a Hamming-windowed sinc low-pass with `taps` coefficients
    (-6 dB at split_hz), the high band is the input minus the low band.
    """
    h = signal.firwin(taps | 1, split_hz, fs=fs)
    low = np.stack([signal.fftconvolve(x[:, c], h, mode="same") for c in range(x.shape[1])], axis=1)
    high = x - low
    with np.errstate(divide="ignore"):
        demand = np.maximum(20.0 * np.log10(np.max(np.abs(low), axis=1)), 0.0)
    gr = reduction_db(demand, fs, 0.0, hold_s, release_s)[:, None]
    return delayed((low * 10.0 ** (-gr / 20.0) + high) * _lin(ceiling_db), latency)


def clipped_sine_fundamental(amplitude: float) -> float:
    """Fundamental amplitude of a sine of the given peak amplitude after hard clipping at 1."""
    if amplitude <= 1.0:
        return amplitude
    r = 1.0 / amplitude
    return float(2.0 * amplitude / np.pi * (np.arcsin(r) + r * np.sqrt(1.0 - r * r)))
