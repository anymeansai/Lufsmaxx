#!/usr/bin/env python3
"""Generate the LufsMaxx measurement test signal.

One stereo 32-bit float WAV plus a JSON manifest that says where every
segment starts and what it contains. The signal is rendered through a
reference limiter (threshold at 0 dBFS, i.e. Gain 0 dB) at several settings;
the analysis tools then read behaviour off the renders:

  latency / transparency ... sync impulses, low-level sweep
  threshold and ceiling .... stepped 1 kHz sine
  static curves ............ slow 100 Hz amplitude ramp, low-level steps
  attack / hold / release .. tone bursts over a quiet bed (the bed shows the gain)
  band split ............... loud tone + quiet probe tone stepped in frequency
  programme dependence ..... noise and chord with level steps, dense bursts
  stereo linking ........... one-sided bursts against quiet tones on the other side
  inter-sample peaks ....... fs/4 sine at 45 degrees
  real-world behaviour ..... synthetic drum / bass / pad mix

All levels are dBFS sample peak. Levels above 0 dBFS are intentional: the file
is float and the limiter under test has its threshold at 0 dBFS.

Usage: make_test_signal.py [--fs 48000] [--out DIR]
"""
from __future__ import annotations

import argparse
import json
import os

import numpy as np
import soundfile as sf

VERSION = 1
MIX_DRIVE = 0.8
BASS_GAIN = 0.42
PAD_GAIN = 0.07


def db(x: float) -> float:
    return float(10.0 ** (x / 20.0))


class Builder:
    def __init__(self, fs: int):
        self.fs = fs
        self.chunks: list[np.ndarray] = []
        self.pos = 0
        self.segments: list[dict] = []

    def n(self, seconds: float) -> int:
        return int(round(seconds * self.fs))

    def add(self, name: str, x: np.ndarray, **info) -> None:
        """Append a mono (n,) or stereo (n, 2) block and record it."""
        if x.ndim == 1:
            x = np.stack([x, x], axis=1)
        self.segments.append({"name": name, "start": self.pos, "length": int(len(x)), **info})
        self.chunks.append(x.astype(np.float64))
        self.pos += len(x)

    def silence(self, seconds: float) -> None:
        n = self.n(seconds)
        self.chunks.append(np.zeros((n, 2)))
        self.pos += n

    def result(self) -> np.ndarray:
        return np.concatenate(self.chunks, axis=0)


def fade(x: np.ndarray, fs: int, ms: float = 5.0, at_start: bool = True, at_end: bool = True) -> np.ndarray:
    n = max(1, int(round(ms * 1e-3 * fs)))
    w = 0.5 - 0.5 * np.cos(np.pi * (np.arange(n) + 0.5) / n)
    if x.ndim == 2:
        w = w[:, None]
    y = x.copy()
    if at_start:
        y[:n] *= w
    if at_end:
        y[-n:] *= w[::-1]
    return y


def sine(fs: int, f: float, n: int, phase: float = 0.0) -> np.ndarray:
    return np.sin(2.0 * np.pi * f * np.arange(n) / fs + phase)


def pink_noise(rng: np.random.Generator, n: int) -> np.ndarray:
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.arange(len(spec), dtype=np.float64)
    f[0] = 1.0
    y = np.fft.irfft(spec / np.sqrt(f), n)
    return y / np.sqrt(np.mean(y * y))


def one_pole_lp(x: np.ndarray, fs: int, fc: float) -> np.ndarray:
    a = 1.0 - np.exp(-2.0 * np.pi * fc / fs)
    y = np.empty_like(x)
    s = 0.0
    for i, v in enumerate(x):
        s += a * (v - s)
        y[i] = s
    return y


def synth_mix(fs: int, seconds: float, rng: np.random.Generator) -> np.ndarray:
    """Dense synthetic mix: kick, snare, hats, bass, pad. Stereo, unit peak."""
    n = int(round(seconds * fs))
    t = np.arange(n) / fs
    L = np.zeros(n)
    R = np.zeros(n)
    beat = 0.5  # 120 BPM

    def place(buf: np.ndarray, start_s: float, x: np.ndarray, gain: float = 1.0) -> None:
        i = int(round(start_s * fs))
        if i >= n:
            return
        m = min(len(x), n - i)
        buf[i:i + m] += gain * x[:m]

    # kick on every beat: pitch sweep 150 -> 45 Hz with a short click
    kn = int(0.32 * fs)
    kt = np.arange(kn) / fs
    kf = 45.0 + 105.0 * np.exp(-kt / 0.035)
    kick = np.sin(2.0 * np.pi * np.cumsum(kf) / fs) * np.exp(-kt / 0.11)
    kick[: int(0.002 * fs)] += 0.6 * np.exp(-np.arange(int(0.002 * fs)) / (0.0004 * fs))
    # snare on beats 2 and 4
    sn = int(0.22 * fs)
    st = np.arange(sn) / fs
    snare = (rng.standard_normal(sn) - one_pole_lp(rng.standard_normal(sn), fs, 300.0)) * np.exp(-st / 0.055)
    snare += 0.5 * np.sin(2.0 * np.pi * 190.0 * st) * np.exp(-st / 0.04)
    # hats on eighth notes
    hn = int(0.05 * fs)
    ht = np.arange(hn) / fs
    hraw = rng.standard_normal(hn)
    hat = (hraw - one_pole_lp(hraw, fs, 6000.0)) * np.exp(-ht / 0.012)

    nbeats = int(np.ceil(seconds / beat))
    for b in range(nbeats):
        place(L, b * beat, kick, 1.0)
        place(R, b * beat, kick, 1.0)
        if b % 2 == 1:
            place(L, b * beat, snare, 0.42)
            place(R, b * beat, snare, 0.38)
        for e in range(2):
            pan = 0.35 if (2 * b + e) % 2 else -0.35
            place(L, b * beat + e * beat / 2, hat, 0.16 * (1.0 - pan))
            place(R, b * beat + e * beat / 2, hat, 0.16 * (1.0 + pan))

    # bass: 55 Hz with harmonics, ducked on each kick
    duck = np.ones(n)
    for b in range(nbeats):
        i = int(round(b * beat * fs))
        m = min(int(0.2 * fs), n - i)
        if m > 0:
            duck[i:i + m] = np.minimum(duck[i:i + m], 1.0 - 0.7 * np.exp(-np.arange(m) / (0.06 * fs)))
    bass = sum(np.sin(2.0 * np.pi * 55.0 * k * t) / k for k in (1, 2, 3, 4, 5)) * BASS_GAIN * duck
    L += bass
    R += bass

    # pad: A major-ish chord, slightly different detune left and right
    for f in (220.0, 277.18, 329.63, 440.0):
        L += PAD_GAIN * np.sin(2.0 * np.pi * f * 1.0015 * t + 0.3)
        R += PAD_GAIN * np.sin(2.0 * np.pi * f * 0.9985 * t + 1.1)
    L += pink_noise(rng, n) * 0.03
    R += pink_noise(rng, n) * 0.03

    y = np.stack([L, R], axis=1)
    y /= np.max(np.abs(y))
    y = np.tanh(MIX_DRIVE * y)  # mild saturation: denser, closer to a finished hot mix
    y = fade(y, fs, 10.0)
    return y / np.max(np.abs(y))


def build(fs: int) -> tuple[np.ndarray, dict]:
    b = Builder(fs)
    rng = np.random.default_rng(20261201)
    ms = fs // 1000  # samples per millisecond (fs is a multiple of 1000 here)

    # ---- 0. lead-in and sync impulse -------------------------------------------------
    b.silence(0.5)
    imp = np.zeros(b.n(0.25))
    imp[0] = db(-20.0)
    b.add("sync_start", imp, kind="impulse", level_db=-20.0)

    # ---- 1. low-level sweep (nothing should limit) ----------------------------------
    n = b.n(2.0)
    f0, f1 = 20.0, 22000.0
    tt = np.arange(n) / fs
    k = np.log(f1 / f0)
    phase = 2.0 * np.pi * f0 * 2.0 / k * (np.exp(tt / 2.0 * k) - 1.0)
    b.add("sweep_low", fade(db(-20.0) * np.sin(phase), fs, 10.0), kind="sweep", f0=f0, f1=f1, level_db=-20.0)
    b.silence(0.25)

    # ---- 2. stepped 1 kHz sine through the threshold --------------------------------
    levels = [-12.0, -6.0, -3.0, -1.0, 0.0, 1.0, 2.0, 3.0, 4.5, 6.0, 9.0, 12.0]
    step = b.n(0.2)
    amp = np.concatenate([np.full(step, db(l)) for l in levels])
    x = amp * sine(fs, 1000.0, len(amp))
    b.add("steps_1k", fade(x, fs, 2.0), kind="steps", freq=1000.0, levels_db=levels, step=step)
    b.silence(0.4)

    # ---- 3. slow 100 Hz amplitude ramp (static curve) -------------------------------
    n = b.n(3.0)
    ramp_db = np.linspace(-30.0, 6.0, n)
    x = (10.0 ** (ramp_db / 20.0)) * sine(fs, 100.0, n)
    b.add("ramp_100", fade(x, fs, 5.0), kind="ramp", freq=100.0, from_db=-30.0, to_db=6.0)
    b.silence(0.4)

    # ---- 4. bursts over a bed: 1 kHz -------------------------------------------------
    def bursts(freq: float, bed_db: float, burst_db: float, durs: list[int], pre: int, post: int):
        amp_parts, marks, pos = [], [], 0
        for d in durs:
            amp_parts += [np.full(pre, db(bed_db)), np.full(d, db(burst_db)), np.full(post, db(bed_db))]
            marks.append({"start": pos + pre, "length": d})
            pos += pre + d + post
        a = np.concatenate(amp_parts)
        return fade(a * sine(fs, freq, len(a)), fs, 5.0), marks

    x, marks = bursts(1000.0, -14.0, 6.0, [1 * ms, 5 * ms, 20 * ms, 100 * ms, 400 * ms], b.n(0.15), b.n(0.45))
    b.add("bursts_1k", x, kind="bursts", freq=1000.0, bed_db=-14.0, burst_db=6.0, bursts=marks)
    b.silence(0.25)

    # ---- 5. bursts over a bed: 80 Hz -------------------------------------------------
    per80 = fs // 80
    x, marks = bursts(80.0, -14.0, 6.0, [per80, 4 * per80, 32 * per80], b.n(0.15), b.n(0.5))
    b.add("bursts_80", x, kind="bursts", freq=80.0, bed_db=-14.0, burst_db=6.0, bursts=marks)
    b.silence(0.25)

    # ---- 6. dense bursts, then an isolated one ---------------------------------------
    n = b.n(1.9)
    a = np.full(n, db(-14.0))
    marks = []
    for i in range(24):
        s = b.n(0.1) + i * 25 * ms
        a[s:s + 3 * ms] = db(6.0)
        marks.append({"start": s, "length": 3 * ms})
    s = b.n(0.1) + 24 * 25 * ms + b.n(0.6)
    a[s:s + 3 * ms] = db(6.0)
    marks.append({"start": s, "length": 3 * ms, "isolated": True})
    b.add("dense_bursts", fade(a * sine(fs, 1000.0, n), fs, 5.0), kind="bursts", freq=1000.0,
          bed_db=-14.0, burst_db=6.0, bursts=marks)
    b.silence(0.25)

    # ---- 7. band-split probes: loud tone + quiet stepped probe ----------------------
    def probe_segment(name: str, loud_f: float, probes: list[float]):
        lead, stp = b.n(0.3), b.n(0.25)
        n = lead + stp * len(probes)
        x = db(10.0) * sine(fs, loud_f, n)
        pm = []
        for i, pf in enumerate(probes):
            s = lead + i * stp
            x[s:s + stp] += fade(db(-30.0) * sine(fs, pf, stp), fs, 10.0)
            pm.append({"freq": pf, "start": s, "length": stp})
        b.add(name, fade(x, fs, 10.0), kind="probe", loud_freq=loud_f, loud_db=10.0, probe_db=-30.0, probes=pm)
        b.silence(0.3)

    probe_segment("xover_low", 60.0, [43.0, 90.0, 150.0, 210.0, 330.0, 450.0, 690.0, 1050.0, 2010.0])
    probe_segment("xover_mid", 400.0, [600.0, 700.0, 900.0, 1000.0, 1400.0, 2200.0])
    probe_segment("xover_high", 2000.0, [3000.0, 3500.0, 4500.0, 5000.0, 5500.0, 7000.0, 9000.0, 13000.0])

    # ---- 8. noise with a level step --------------------------------------------------
    n1, n2, n3 = b.n(0.8), b.n(0.8), b.n(0.6)
    g = np.concatenate([np.full(n1, db(-12.0)), np.full(n2, db(-4.0)), np.full(n3, db(-12.0))])
    b.add("noise_step", fade(g * pink_noise(rng, len(g)), fs, 5.0), kind="level_step", source="pink",
          rms_db=[-12.0, -4.0, -12.0], lengths=[n1, n2, n3])
    b.silence(0.3)

    # ---- 9. chord with a level step --------------------------------------------------
    n = n1 + n2 + n3
    chord = sum(sine(fs, f, n, ph) for f, ph in ((220.0, 0.0), (277.18, 0.7), (329.63, 1.9)))
    chord /= np.max(np.abs(chord))
    g = np.concatenate([np.full(n1, db(2.0)), np.full(n2, db(8.0)), np.full(n3, db(2.0))])
    b.add("chord_step", fade(g * chord, fs, 5.0), kind="level_step", source="chord",
          peak_db=[2.0, 8.0, 2.0], lengths=[n1, n2, n3])
    b.silence(0.3)

    # ---- 10. low bursts against a high bed (same channel), then one-sided -----------
    def gated(freq: float, level_db: float, n: int, on: int, off: int, count: int, lead: int):
        a = np.zeros(n)
        marks = []
        for i in range(count):
            s = lead + i * (on + off)
            a[s:s + on] = db(level_db)
            marks.append({"start": s, "length": on})
        return a * sine(fs, freq, n), marks

    n = b.n(1.1)
    per60 = fs // 60
    lo, marks = gated(60.0, 10.0, n, 6 * per60, 12 * per60, 3, b.n(0.1))
    hi = db(-14.0) * sine(fs, 3000.0, n)
    b.add("lowburst_highbed", fade(lo + hi, fs, 5.0), kind="cross_band", burst_freq=60.0, burst_db=10.0,
          bed_freq=3000.0, bed_db=-14.0, bursts=marks)
    b.silence(0.3)

    n = b.n(1.4)
    lo, marks = gated(60.0, 10.0, n, 6 * per60, 12 * per60, 4, b.n(0.1))
    right = db(-30.0) * sine(fs, 90.0, n) + db(-30.0) * sine(fs, 3000.0, n)
    b.add("stereo_link", np.stack([fade(lo, fs, 5.0), fade(right, fs, 5.0)], axis=1), kind="stereo",
          left_burst_freq=60.0, left_burst_db=10.0, right_freqs=[90.0, 3000.0], right_db=-30.0, bursts=marks)
    b.silence(0.3)

    # ---- 11. inter-sample peaks ------------------------------------------------------
    n = b.n(0.4)
    a = np.sqrt(2.0) * db(-0.5)  # sample peak -0.5 dBFS, true peak +2.51 dBFS
    b.add("isp_fs4", fade(a * sine(fs, fs / 4.0, n, np.pi / 4.0), fs, 5.0), kind="isp", freq=fs / 4.0,
          sample_peak_db=-0.5, true_peak_db=float(20.0 * np.log10(a)))
    b.silence(0.2)
    n = b.n(0.3)
    b.add("tone_5k_hot", fade(db(3.0) * sine(fs, 5000.0, n), fs, 5.0), kind="tone", freq=5000.0, level_db=3.0)
    b.silence(0.3)

    # ---- 12. low-level steps and bursts (low-level lift) ----------------------------
    levels = [-60.0, -40.0, -25.0, -17.0, -13.0, -10.0, -6.0, -2.0]
    step = b.n(0.25)
    amp = np.concatenate([np.full(step, db(l)) for l in levels])
    b.add("lowlevel_steps", fade(amp * sine(fs, 1000.0, len(amp)), fs, 2.0), kind="steps", freq=1000.0,
          levels_db=levels, step=step)
    b.silence(0.25)

    n = b.n(2.1)
    a = np.full(n, db(-40.0))
    s1, s2 = b.n(0.3), b.n(0.3) + 5 * ms + b.n(0.6)
    a[s1:s1 + 5 * ms] = db(-6.0)
    a[s2:s2 + b.n(0.5)] = db(-6.0)
    b.add("lowlevel_bursts", fade(a * sine(fs, 1000.0, n), fs, 5.0), kind="bursts", freq=1000.0, bed_db=-40.0,
          burst_db=-6.0, bursts=[{"start": s1, "length": 5 * ms}, {"start": s2, "length": b.n(0.5)}])
    b.silence(0.3)

    # ---- 13. synthetic mix -----------------------------------------------------------
    b.add("mix", db(8.5) * synth_mix(fs, 5.5, rng), kind="mix", peak_db=8.5)
    b.silence(0.5)

    # ---- 14. closing sync impulse and tail -------------------------------------------
    imp = np.zeros(b.n(0.25))
    imp[0] = db(-20.0)
    b.add("sync_end", imp, kind="impulse", level_db=-20.0)
    b.silence(1.0)

    x = b.result()
    manifest = {
        "version": VERSION,
        "sample_rate": fs,
        "channels": 2,
        "frames": int(len(x)),
        "seconds": len(x) / fs,
        "threshold_dbfs": 0.0,
        "note": "Levels are dBFS sample peak; the limiter under test has its threshold at 0 dBFS (Gain 0 dB).",
        "segments": b.segments,
    }
    return x, manifest


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--fs", type=int, default=48000)
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "measurement-kit"))
    args = ap.parse_args()
    if args.fs % 1000 != 0:
        raise SystemExit("this generator expects a sample rate that is a multiple of 1000 Hz")

    x, manifest = build(args.fs)
    os.makedirs(args.out, exist_ok=True)
    tag = f"{args.fs // 1000}k"
    wav = os.path.join(args.out, f"LufsMaxx-test-{tag}.wav")
    sf.write(wav, x.astype(np.float32), args.fs, subtype="FLOAT")
    with open(os.path.join(args.out, f"LufsMaxx-test-{tag}.json"), "w") as f:
        json.dump(manifest, f, indent=1)
    peak = 20.0 * np.log10(np.max(np.abs(x)))
    print(f"wrote {wav}: {manifest['seconds']:.2f} s, peak {peak:+.2f} dBFS, {len(manifest['segments'])} segments")
    for s in manifest["segments"]:
        seg = x[s["start"]:s["start"] + s["length"]]
        pk = 20.0 * np.log10(max(np.max(np.abs(seg)), 1e-12))
        print(f"  {s['start'] / args.fs:7.3f} s  {s['length'] / args.fs:6.3f} s  {pk:+7.2f} dBFS  {s['name']}")


if __name__ == "__main__":
    main()
