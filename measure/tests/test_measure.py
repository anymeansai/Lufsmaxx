"""The measurements recover the known behaviour of synthetic renders.

Every synthetic processor (tests/synth.py) has parameters chosen here; the
tolerances say how close the analysis must get. They are tight enough that a
wrong time origin, a wrong reference level or a leaking detector fails.
"""
from __future__ import annotations

import math

import numpy as np
import pytest
from scipy import signal

import synth
from conftest import FS, LATENCY, LIMITER, Render
from lmx import dsp

# ------------------------------------------------------------------------------------------
# renders used only here
# ------------------------------------------------------------------------------------------

SPLITS = {"xover_low": (400.0, 255), "xover_mid": (1200.0, 255)}  # segment -> (split Hz, FIR taps)


@pytest.fixture(scope="session")
def linear_render(kit):
    """Delay and the output gain only: the limiter's own gain is exactly 0 dB everywhere."""
    dry, man = kit
    return Render(dry, man, synth.delay_gain(dry, LATENCY, synth.CEILING_DB))


@pytest.fixture(scope="session")
def two_band_renders(kit):
    dry, man = kit
    return {seg: Render(dry, man, synth.two_band_limiter(dry, FS, f, taps, latency=LATENCY))
            for seg, (f, taps) in SPLITS.items()}


@pytest.fixture(scope="session")
def half_linked_render(kit):
    dry, man = kit
    return Render(dry, man, synth.lookahead_limiter(dry, FS, link=0.5, latency=LATENCY, **LIMITER))


# ------------------------------------------------------------------------------------------
# look-ahead limiter: attack, hold, release
# ------------------------------------------------------------------------------------------

def test_lookahead_hold_release_at_1k(limiter_render):
    look, hold, tau = (1000.0 * LIMITER[k] for k in ("lookahead_s", "hold_s", "release_s"))
    s = limiter_render.seg("bursts_1k")
    assert s["time_resolution_ms"] == pytest.approx(0.96, abs=0.05)
    assert len(s["bursts"]) == 5
    for b in s["bursts"]:
        assert b["gain_burst_peak_db"] == pytest.approx(-6.0, abs=0.02)
        assert b["lookahead_ms"] == pytest.approx(look, abs=0.3)
        f = b["fit1"]
        assert b["best_fit"] == 1
        assert f["hold_ms"] == pytest.approx(hold, abs=1.0)
        assert f["tau_ms"] == pytest.approx(tau, rel=0.03)
        assert f["rms_err_db"] < 0.05
        assert b["hold_01db_ms"] == pytest.approx(hold + tau * math.log(6.0 / 5.9), abs=1.5)
        # the gain falls in a straight line (in dB): half way at half the look-ahead
        assert b["fall_t50_ms"] == pytest.approx(look / 2.0, abs=0.4)
        # 1 dB is left at hold + tau * ln(6): the bed was not quite at rest before (previous tail)
        assert b["recover_1db_ms"] == pytest.approx(hold + tau * math.log(6.0), rel=0.04)
        assert b["recover_3db_ms"] < b["recover_1db_ms"] < b["recover_01db_ms"]
    long = s["bursts"][-1]
    assert long["gr_db"] == pytest.approx(6.0, abs=0.1)


def test_release_at_80hz(limiter_render):
    """Slower carrier, coarser trace: the release still comes out right, the hold within the resolution."""
    hold, tau = 1000.0 * LIMITER["hold_s"], 1000.0 * LIMITER["release_s"]
    s = limiter_render.seg("bursts_80")
    assert s["time_resolution_ms"] == pytest.approx(12.0, abs=0.5)
    for b in s["bursts"]:
        assert b["fit1"]["tau_ms"] == pytest.approx(tau, rel=0.03)
        assert b["fit1"]["hold_ms"] == pytest.approx(hold, abs=3.0)


def _trace_error(render: Render, seg_name: str) -> np.ndarray:
    """Measured gain trace minus the true gain of the synthetic limiter, dB, where the trace has a reading."""
    dry, man = render.dry, render.manifest
    true_gr = synth.reduction_db(np.max(synth._demand_db(dry), axis=1), FS, **LIMITER)
    seg, tr = man.segment(seg_name), render.seg(seg_name)["traces"]["gain"]
    g = np.array([np.nan if v is None else v for v in tr["db"]])
    idx = seg["start"] + np.round((tr["t0_ms"] + tr["dt_ms"] * np.arange(len(g))) * FS / 1000.0).astype(int)
    d = g + true_gr[idx]
    assert np.mean(np.isfinite(d)) > 0.99
    return d[np.isfinite(d)]


def test_gain_trace_follows_the_true_gain(limiter_render):
    d = _trace_error(limiter_render, "bursts_1k")
    assert np.sqrt(np.mean(d * d)) < 0.02
    assert np.percentile(np.abs(d), 99) < 0.05
    assert np.max(np.abs(d)) < 0.3  # corners of the 5 ms fall, smoothed over +-1 ms
    d = _trace_error(limiter_render, "bursts_80")
    assert np.sqrt(np.mean(d * d)) < 0.25  # +-12.5 ms smoothing of a 5 ms fall


def test_slower_limiter_reads_slower(slow_render):
    s = slow_render.seg("bursts_1k")
    for b in s["bursts"]:
        assert b["fit1"]["hold_ms"] == pytest.approx(40.0, abs=1.0)
        assert b["fit1"]["tau_ms"] == pytest.approx(250.0, rel=0.03)
        # 10 ms look-ahead, but the first ~1 ms of the fall hides under the previous burst's tail
        # (0.6 dB left after 600 ms with tau 250 ms): the gain visibly starts 8.4 to 8.9 ms early.
        assert 8.2 < b["lookahead_ms"] < 9.2


def test_two_exponential_release(kit):
    dry, man = kit
    r = Render(dry, man, synth.two_stage_limiter(dry, FS, hold_s=0.010, release_fast_s=0.020,
                                                 release_slow_s=0.300, share_fast=0.5, latency=LATENCY))
    for b in r.seg("bursts_1k")["bursts"]:
        f = b["fit2"]
        assert b["best_fit"] == 2
        assert f["hold_ms"] == pytest.approx(10.0, abs=1.0)
        assert f["tau_fast_ms"] == pytest.approx(20.0, rel=0.05)
        assert f["tau_slow_ms"] == pytest.approx(300.0, rel=0.05)
        assert f["frac_fast"] == pytest.approx(0.5, abs=0.03)
        assert f["rms_err_db"] < 0.02


def test_dense_bursts_release(kit, limiter_render):
    """A programme-dependent release is slower after the dense train; a fixed one is not."""
    d = limiter_render.seg("dense_bursts")["dense"]
    assert d["tau_ratio"] == pytest.approx(1.0, abs=0.05)
    assert len(d["train_gr_peak_db"]) == 24
    assert d["train_bed_gain_min_db"] == pytest.approx(-6.0, abs=0.1)  # 25 ms gaps < hold + release
    dry, man = kit
    p = Render(dry, man, synth.programme_limiter(dry, FS, latency=LATENCY)).seg("dense_bursts")["dense"]
    assert p["tau_ratio"] > 1.4
    assert p["recover_1db_ratio"] > 1.3
    assert p["after_isolated"]["tau_ms"] < 60.0  # mostly the 40 ms fast release


# ------------------------------------------------------------------------------------------
# static curves: clipper against limiter
# ------------------------------------------------------------------------------------------

def test_clipper_static_curves(clip_render):
    s = clip_render.seg("steps_1k")
    levels = clip_render.manifest.segment("steps_1k")["levels_db"]
    assert len(s["steps"]) == len(levels)
    for row, level in zip(s["steps"], levels):
        a = dsp.lin(level)
        expect = float(dsp.db(synth.clipped_sine_fundamental(a)) - level)
        assert row["in_db"] == pytest.approx(level, abs=0.01)
        assert row["gain_db"] == pytest.approx(expect, abs=0.02)
        assert row["out_peak_db"] <= 1e-6
        if level >= 3.0:
            assert row["thd_db"] > -25.0
        elif level <= 0.0:
            assert row["thd_db"] < -100.0
    assert 0.0 < s["threshold_in_db"] < 1.0
    r = clip_render.seg("ramp_100")
    assert r["shape"] == "memoryless"
    assert r["scatter_db"] < -50.0
    assert r["max_out_peak_db"] == pytest.approx(0.0, abs=1e-3)


def test_limiter_and_linear_ramp(limiter_render, linear_render):
    r = limiter_render.seg("ramp_100")
    assert r["shape"] == "gain-riding"
    assert r["scatter_db"] > -25.0
    assert r["linear_gain_db"] == pytest.approx(0.0, abs=0.01)
    assert 0.0 < r["threshold_in_db"] < 0.5
    assert r["gain_top_db"] == pytest.approx(-5.6, abs=0.3)  # 0 dB out of a +5.6 dB (mean of top cycles) input
    lin = linear_render.seg("ramp_100")
    assert lin["shape"] == "linear"
    assert lin["threshold_in_db"] is None
    st = limiter_render.seg("steps_1k")
    assert st["max_out_peak_db"] == pytest.approx(0.0, abs=0.01)
    assert st["steps"][-1]["thd_db"] < -100.0  # a slow gain does not distort a steady tone


# ------------------------------------------------------------------------------------------
# band split and coupling
# ------------------------------------------------------------------------------------------

@pytest.mark.parametrize("seg_name", sorted(SPLITS))
def test_two_band_split(two_band_renders, seg_name):
    split, taps = SPLITS[seg_name]
    s = two_band_renders[seg_name].seg(seg_name)
    assert s["loud_gain_db"] == pytest.approx(-10.0, abs=0.1)
    truth = synth.low_band_response(FS, split, taps, [p["freq_hz"] for p in s["probes"]])
    for p, h in zip(s["probes"], truth):
        assert p["band_share"] == pytest.approx(h, abs=0.02), p["freq_hz"]
    assert s["split_hz"] == pytest.approx(split, rel=0.10)
    lo, hi = s["split_between_hz"]
    assert lo < split < hi


def test_wideband_limiter_has_no_split(limiter_render):
    s = limiter_render.seg("xover_mid")
    assert s["split_hz"] is None
    assert all(abs(p["band_share"] - 1.0) < 0.05 for p in s["probes"])


def test_cross_band_coupling(limiter_render, two_band_renders):
    wide = limiter_render.seg("lowburst_highbed")["channels"]["L"]
    assert wide["tones"][0]["coupling"] == pytest.approx(1.0, abs=0.05)
    two = two_band_renders["xover_low"].seg("lowburst_highbed")["channels"]["L"]
    assert two["burst_gain_db"] < -8.0
    assert abs(two["tones"][0]["dip_mean_db"]) < 0.1  # the 3 kHz bed lives in the untouched band
    assert abs(two["tones"][0]["coupling"]) < 0.05


def test_stereo_link(limiter_render, unlinked_render, half_linked_render):
    linked = limiter_render.seg("stereo_link")
    assert linked["left"]["burst_gain_db"] == pytest.approx(-10.0, abs=0.1)
    assert linked["link_min"] > 0.95 and linked["link_max"] < 1.05
    free = unlinked_render.seg("stereo_link")
    assert free["left"]["burst_gain_db"] == pytest.approx(-10.0, abs=0.1)
    assert abs(free["link_min"]) < 0.05 and abs(free["link_max"]) < 0.05
    half = half_linked_render.seg("stereo_link")
    assert half["link_min"] == pytest.approx(0.5, abs=0.05)
    assert half["link_max"] == pytest.approx(0.5, abs=0.05)


# ------------------------------------------------------------------------------------------
# programme material, peaks, loudness, sweep
# ------------------------------------------------------------------------------------------

def test_level_step(linear_render, limiter_render, clip_render):
    lin = linear_render.seg("noise_step")
    for k in ("gain_before_db", "gain_during_db", "gain_after_db"):
        assert lin[k] == pytest.approx(0.0, abs=1e-3)
    assert lin["distortion_during_db"] < -100.0
    assert lin["settle_up_ms"] == 0.0 and lin["settle_down_ms"] == 0.0
    lim = limiter_render.seg("noise_step")
    assert lim["gain_during_db"] < lim["gain_before_db"] - 3.0
    assert lim["release_tau_ms"] == pytest.approx(1000.0 * LIMITER["release_s"], rel=0.10)
    assert clip_render.seg("chord_step")["distortion_during_db"] > limiter_render.seg("chord_step")["distortion_during_db"] + 10.0


def test_peaks(clip_render, limiter_render, kit):
    _dry, man = kit
    isp = clip_render.seg("isp_fs4")  # sample peak -0.5 dB: a sample clipper leaves it alone
    assert isp["in_true_peak_db"] == pytest.approx(man.segment("isp_fs4")["true_peak_db"], abs=0.01)
    assert isp["out_peak_db"] == pytest.approx(-0.5, abs=0.01)
    assert isp["out_true_peak_4x_db"] == pytest.approx(2.51, abs=0.02)
    assert isp["out_true_peak_16x_db"] == pytest.approx(2.51, abs=0.02)
    assert isp["gain_db"] == pytest.approx(0.0, abs=1e-3)
    hot = limiter_render.seg("tone_5k_hot")
    assert hot["gain_db"] == pytest.approx(-3.0, abs=0.02)
    assert hot["out_peak_steady_db"] == pytest.approx(0.0, abs=0.01)


def test_loudness_bs1770():
    sos = dsp.k_weighting_sos(48000)
    # the coefficients printed in ITU-R BS.1770-4 for 48 kHz
    assert np.allclose(sos[0], [1.53512485958697, -2.69169618940638, 1.19839281085285,
                                1.0, -1.69065929318241, 0.73248077421585], atol=1e-6)
    assert np.allclose(sos[1], [1.0, -2.0, 1.0, 1.0, -1.99004745483398, 0.99007225036621], atol=1e-6)
    t = np.arange(10 * FS) / FS
    tone = np.sin(2.0 * np.pi * 997.0 * t)
    # a full-scale 1 kHz sine in one channel reads -3.01 LKFS
    assert dsp.loudness_integrated(np.stack([tone, 0 * tone], axis=1), FS) == pytest.approx(-3.01, abs=0.02)
    assert dsp.loudness_integrated(np.stack([tone, tone], axis=1), FS) == pytest.approx(0.0, abs=0.02)
    # gating: silence (absolute gate) and a part 40 dB down (relative gate) change nothing
    base = np.concatenate([tone, np.zeros(5 * FS)])
    l_base = dsp.loudness_integrated(base, FS)
    assert l_base == pytest.approx(-3.01, abs=0.1)  # the blocks across the edge count, by the standard
    assert dsp.loudness_integrated(np.concatenate([base, 0.01 * tone]), FS) == pytest.approx(l_base, abs=1e-9)
    # two parts that both pass the gates: the power mean, (1 + 10^-0.6) / 2 -> -2.04 dB
    assert dsp.loudness_integrated(np.concatenate([tone, 0.5012 * tone]), FS) == pytest.approx(-5.05, abs=0.03)


def test_mix_linear(linear_render):
    m = linear_render.seg("mix")
    assert m["loudness_gain_lu"] == pytest.approx(0.0, abs=1e-3)
    assert m["crest_out_db"] == pytest.approx(m["crest_in_db"], abs=1e-3)
    assert all(abs(b["diff_db"]) < 1e-3 for b in m["spectrum"])
    assert m["out_true_peak_db"] >= m["out_peak_db"]


def test_sweep_sees_a_filter(kit):
    dry, man = kit
    sos = signal.butter(2, 100.0, "highpass", fs=FS, output="sos")
    r = Render(dry, man, synth.delayed(signal.sosfilt(sos, dry, axis=0) * dsp.lin(synth.CEILING_DB), LATENCY))
    s = r.seg("sweep_low")
    _w, h = signal.sosfreqz(sos, worN=np.array(s["freqs_hz"]), fs=FS)
    expect = dsp.db(np.abs(h))
    assert np.max(np.abs(np.array(s["mag_db"]) - expect)) < 0.1
    assert not s["flat"]
    assert s["not_flat"][0]["hz"] < 200.0
