"""Signal helpers shared by the measurements.

Levels: `db` is for amplitudes (20 log10), `db10` for powers (10 log10).
Both stop at -200 dB so results are always finite.
"""
from __future__ import annotations

import numpy as np
from scipy import fft as sfft
from scipy import signal

DB_FLOOR = -200.0


def db(a):
    """Amplitude (or amplitude ratio) in dB, never below -200."""
    return 20.0 * np.log10(np.maximum(np.abs(np.asarray(a, dtype=np.float64)), 1e-10))


def db10(p):
    """Power (or power ratio) in dB, never below -200."""
    return 10.0 * np.log10(np.maximum(np.asarray(p, dtype=np.float64), 1e-20))


def lin(d):
    """dB to amplitude ratio."""
    return 10.0 ** (np.asarray(d, dtype=np.float64) / 20.0)


def peak(x) -> float:
    x = np.asarray(x)
    return float(np.max(np.abs(x))) if x.size else 0.0


def rms(x) -> float:
    x = np.asarray(x, dtype=np.float64)
    return float(np.sqrt(np.mean(x * x))) if x.size else 0.0


# ---------------------------------------------------------------------------------------
# sinusoids at known frequencies
# ---------------------------------------------------------------------------------------

def tone_fit(x: np.ndarray, fs: float, freqs, window: bool = True) -> np.ndarray:
    """Least-squares fit of sinusoids at known frequencies.

    Returns one complex amplitude c per frequency so that
    x[n] ~ sum_k Re(c_k * exp(2j*pi*f_k*n/fs)), n counted from the first sample.
    abs(c_k) is the peak amplitude of component k.

    With `window`, samples are weighted by a 4-term Blackman-Harris window:
    components that are NOT in `freqs` and lie more than 4/T Hz away from a
    fitted frequency (T = length in seconds) are rejected by more than 90 dB.
    Components closer than that must be listed in `freqs`; the joint fit then
    separates them exactly. Fitted frequencies should be at least 1.5/T apart.
    """
    x = np.asarray(x, dtype=np.float64)
    n = len(x)
    freqs = np.atleast_1d(np.asarray(freqs, dtype=np.float64))
    t = np.arange(n) / fs
    arg = 2.0 * np.pi * np.outer(t, freqs)
    basis = np.concatenate([np.cos(arg), -np.sin(arg)], axis=1)
    if window:
        w = np.sqrt(np.maximum(signal.windows.blackmanharris(n, sym=False), 0.0))
        basis = basis * w[:, None]
        x = x * w
    # Normal equations: the columns are near-orthogonal sinusoids, so this is well conditioned.
    try:
        sol = np.linalg.solve(basis.T @ basis, basis.T @ x)
    except np.linalg.LinAlgError:
        sol, *_ = np.linalg.lstsq(basis, x, rcond=None)
    k = len(freqs)
    return sol[:k] + 1j * sol[k:]


def tone_model(c, fs: float, freqs, n: int) -> np.ndarray:
    """The signal that `tone_fit` describes: sum of the fitted sinusoids over n samples."""
    t = np.arange(n) / fs
    freqs = np.atleast_1d(np.asarray(freqs, dtype=np.float64))
    return np.real(np.exp(2j * np.pi * np.outer(t, freqs)) @ np.atleast_1d(c))


def demod_kernel(fs: float, null_freq: float, periods: float = 2.0) -> np.ndarray:
    """Smoothing kernel for `demodulate`: a Hann window spanning `periods` periods of `null_freq`.

    With periods = 2 its spectrum is zero at every multiple of null_freq/2 from
    null_freq upward, so anything that sits a multiple of null_freq away from the
    demodulated tone (the tone's own image, its harmonics, harmonics of a burst
    at null_freq) is removed exactly while it is stationary.
    The 10-90 % step response takes 0.48 * periods / null_freq seconds.
    """
    n = max(2, int(round(periods * fs / null_freq)))
    h = signal.windows.hann(n + 1, sym=True)  # odd length: no half-sample shift
    return h / np.sum(h)


def demodulate(x: np.ndarray, fs: float, f: float, kernel: np.ndarray) -> np.ndarray:
    """Complex amplitude of the component at f Hz over time (same length as x).

    x is multiplied by exp(-2j*pi*f*n/fs) and smoothed with `kernel` (zero phase).
    abs() of the result is the peak amplitude of the tone; the phase is relative
    to a cosine that starts at the first sample.
    """
    x = np.asarray(x, dtype=np.float64)
    n = np.arange(len(x))
    z = x * np.exp(-2j * np.pi * f * n / fs)
    return 2.0 * signal.fftconvolve(z, kernel, mode="same")


def kernel_rise_ms(fs: float, kernel: np.ndarray) -> float:
    """10-90 % rise time of the kernel's step response, in ms."""
    s = np.cumsum(kernel)
    i10 = int(np.searchsorted(s, 0.1))
    i90 = int(np.searchsorted(s, 0.9))
    return 1000.0 * (i90 - i10) / fs


# ---------------------------------------------------------------------------------------
# peaks
# ---------------------------------------------------------------------------------------

_tp_filters: dict[int, np.ndarray] = {}


def oversample(x: np.ndarray, factor: int) -> np.ndarray:
    """Band-limited interpolation by an integer factor (Kaiser-windowed sinc, 32 input samples each side)."""
    if factor <= 1:
        return np.asarray(x, dtype=np.float64)
    if factor not in _tp_filters:
        _tp_filters[factor] = signal.firwin(2 * 32 * factor + 1, 1.0 / factor, window=("kaiser", 10.0))
    return signal.resample_poly(np.asarray(x, dtype=np.float64), factor, 1, axis=0, window=_tp_filters[factor])


def true_peak(x: np.ndarray, factor: int = 4) -> float:
    """Largest magnitude of the waveform interpolated by `factor` (never less than the sample peak)."""
    x = np.asarray(x, dtype=np.float64)
    if x.size == 0:
        return 0.0
    return max(peak(x), peak(oversample(x, factor)))


# ---------------------------------------------------------------------------------------
# loudness (ITU-R BS.1770-4)
# ---------------------------------------------------------------------------------------

def k_weighting_sos(fs: float) -> np.ndarray:
    """The two K-weighting biquads for any sample rate.

    Analogue prototypes of the BS.1770 filters (shelf at 1682 Hz, +4 dB; high-pass
    at 38 Hz) mapped with the bilinear transform. At 48 kHz this reproduces the
    coefficients printed in the standard.
    """
    f0, gain_db, q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    k = np.tan(np.pi * f0 / fs)
    vh = 10.0 ** (gain_db / 20.0)
    vb = vh ** 0.4996667741545416
    a0 = 1.0 + k / q + k * k
    shelf = [(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
             1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0]
    f0, q = 38.13547087602444, 0.5003270373238773
    k = np.tan(np.pi * f0 / fs)
    a0 = 1.0 + k / q + k * k
    hp = [1.0, -2.0, 1.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0]
    return np.array([shelf, hp])


def loudness_integrated(x: np.ndarray, fs: float) -> float:
    """Gated integrated loudness in LUFS (BS.1770-4) of a mono or stereo signal (frames x channels).

    400 ms blocks with 75 % overlap, absolute gate at -70 LUFS, relative gate
    10 LU under the mean of what passed the absolute gate. Channel weights 1.
    Returns -200 for silence or a signal shorter than one block.
    """
    x = np.asarray(x, dtype=np.float64)
    if x.ndim == 1:
        x = x[:, None]
    y = signal.sosfilt(k_weighting_sos(fs), x, axis=0)
    block, hop = int(round(0.4 * fs)), int(round(0.1 * fs))
    if len(y) < block:
        return DB_FLOOR
    csum = np.concatenate([np.zeros((1, y.shape[1])), np.cumsum(y * y, axis=0)])
    starts = np.arange(0, len(y) - block + 1, hop)
    z = np.sum((csum[starts + block] - csum[starts]) / block, axis=1)  # summed over channels
    lk = -0.691 + db10(z)
    keep = lk > -70.0
    if not np.any(keep):
        return DB_FLOOR
    rel = -0.691 + db10(np.mean(z[keep])) - 10.0
    keep &= lk > rel
    if not np.any(keep):
        return DB_FLOOR
    return float(-0.691 + db10(np.mean(z[keep])))


# ---------------------------------------------------------------------------------------
# spectra
# ---------------------------------------------------------------------------------------

OCTAVE_CENTRES = [31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0]


def octave_band_power(x: np.ndarray, fs: float, centres=OCTAVE_CENTRES) -> np.ndarray:
    """Long-term power in octave bands (all channels summed), from a Welch spectrum."""
    x = np.asarray(x, dtype=np.float64)
    if x.ndim == 1:
        x = x[:, None]
    nper = int(min(len(x), 16384))
    f, p = signal.welch(x, fs, nperseg=nper, axis=0)
    p = np.sum(p, axis=1)
    out = []
    for fc in centres:
        sel = (f >= fc / np.sqrt(2.0)) & (f < min(fc * np.sqrt(2.0), fs / 2.0))
        out.append(np.sum(p[sel]) * (f[1] - f[0]))
    return np.array(out)


def fraction_octave_centres(f_lo: float, f_hi: float, per_octave: int) -> np.ndarray:
    """Band centres 1000 * 2^(k/per_octave) Hz that lie in [f_lo, f_hi]."""
    k_lo = int(np.ceil(per_octave * np.log2(f_lo / 1000.0) - 1e-9))
    k_hi = int(np.floor(per_octave * np.log2(f_hi / 1000.0) + 1e-9))
    return 1000.0 * 2.0 ** (np.arange(k_lo, k_hi + 1) / per_octave)


def fractional_shift(x: np.ndarray, samples: float) -> np.ndarray:
    """x (frames x channels) delayed by any number of samples (negative: earlier), by a phase ramp on its spectrum.

    The file is zero-padded by 8192 frames first, so a shift of up to that many
    samples does not wrap around.
    """
    x = np.asarray(x, dtype=np.float64)
    x2 = x if x.ndim == 2 else x[:, None]
    n = len(x2)
    m = sfft.next_fast_len(n + 8192, real=True)
    f = np.fft.rfftfreq(m)
    spec = sfft.rfft(x2, m, axis=0) * np.exp(-2j * np.pi * f * samples)[:, None]
    out = sfft.irfft(spec, m, axis=0)[:n]
    return out if x.ndim == 2 else out[:, 0]


def short_time_gain(x: np.ndarray, y: np.ndarray, fs: float, frame_s: float = 0.010, hop_s: float = 0.005):
    """RMS level of y against x in short frames (all channels pooled).

    Returns (t, gain_db, valid): frame centres in seconds from the first sample,
    the gain in dB, and False where the input frame is too quiet to give a ratio
    (more than 60 dB under the loudest frame).
    """
    x = np.atleast_2d(np.asarray(x, dtype=np.float64).T).T
    y = np.atleast_2d(np.asarray(y, dtype=np.float64).T).T
    n, hop = int(round(frame_s * fs)), int(round(hop_s * fs))
    cx = np.concatenate([[0.0], np.cumsum(np.sum(x * x, axis=1))])
    cy = np.concatenate([[0.0], np.cumsum(np.sum(y * y, axis=1))])
    starts = np.arange(0, len(x) - n + 1, hop)
    ex = cx[starts + n] - cx[starts]
    ey = cy[starts + n] - cy[starts]
    valid = ex > np.max(ex) * 1e-6 if len(ex) else np.zeros(0, dtype=bool)
    g = db10(ey / np.maximum(ex, 1e-30))
    t = (starts + n / 2.0) / fs
    return t, np.where(valid, g, np.nan), valid
