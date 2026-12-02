"""Renders the other tests do not cover: each one used to give a wrong number without a warning.

A fraction-of-a-sample delay, a mono export, swapped or polarity-flipped
channels, another ceiling, a hold shorter than the detector can see, and a
release much slower than the gaps between bursts.
"""
from __future__ import annotations

import math

import numpy as np
import pytest

import synth
from conftest import FS, LATENCY, LIMITER, Render
from lmx import analysis, compare, io


def _analyse(kit, render, only, ceiling=synth.CEILING_DB):
    dry, man = kit
    res, _al = analysis.analyze(dry, render, man, ceiling, only=only)
    return io.to_jsonable(res)


def test_fraction_of_a_sample_is_removed(kit, limiter_render):
    """A render 0.37 samples late must measure like the same render on the sample grid."""
    only = ["sync_start", "noise_step", "chord_step"]
    frac = _analyse(kit, synth.fractional_delay(limiter_render.raw, 0.37), only)
    assert frac["alignment"]["subsample_removed"] == pytest.approx(0.37, abs=0.01)
    imp = frac["segments"]["sync_start"]
    assert imp["offset_samples"] == 0
    assert imp["gain_db"] == pytest.approx(0.0, abs=0.01)  # was -2.05 dB
    assert imp["energy_db"] == pytest.approx(0.0, abs=0.01)
    for name in ("noise_step", "chord_step"):
        ref = limiter_render.seg(name)
        got = frac["segments"][name]
        for part in ("before", "during", "after"):  # was about -12 dB for the noise
            assert got[f"distortion_{part}_db"] == pytest.approx(ref[f"distortion_{part}_db"], abs=0.5)


def test_mono_render_is_refused(kit, limiter_render):
    with pytest.raises(ValueError, match="channel"):
        _analyse(kit, limiter_render.raw[:, :1], ["steps_1k"])


def test_one_channel_inverted_is_undone_and_reported(kit, limiter_render):
    r = limiter_render.raw.copy()
    r[:, 1] *= -1.0
    res = _analyse(kit, r, ["stereo_link"])
    assert res["alignment"]["delay_samples"] == LATENCY
    assert res["alignment"]["polarity_per_channel"] == [1, -1]
    assert res["alignment"]["corr"] > 0.999
    assert any("polarity-inverted" in p for p in res["problems"])
    assert res["segments"]["stereo_link"]["link_min"] == pytest.approx(1.0, abs=0.05)


@pytest.mark.parametrize("how", ["swapped", "mono_sum"])
def test_mixed_channels_give_no_link(kit, limiter_render, how):
    r = limiter_render.raw
    r = r[:, ::-1].copy() if how == "swapped" else np.repeat(np.mean(r, axis=1, keepdims=True), 2, axis=1)
    st = _analyse(kit, r, ["stereo_link"])
    s = st["segments"]["stereo_link"]
    assert s["crosstalk_db"] > -40.0
    assert s["link_min"] is None and s["link_max"] is None
    assert any(p.startswith("stereo_link:") and "swapped or mixed" in p for p in st["problems"])
    assert limiter_render.seg("stereo_link")["crosstalk_db"] < -100.0


def test_other_ceiling(kit, limiter_render):
    """The same limiter at a -1 dBFS ceiling measures the same once --ceiling-db says so."""
    only = ["steps_1k", "bursts_1k"]
    dry, _man = kit
    lower = synth.lookahead_limiter(dry, FS, latency=LATENCY, ceiling_db=-1.0, **LIMITER)
    right = _analyse(kit, lower, only, ceiling=-1.0)
    assert not right["problems"]
    base = _analyse(kit, limiter_render.raw, only)
    assert compare.compare(right, base)["score"] < 1e-6
    wrong = _analyse(kit, lower, only, ceiling=-0.1)
    assert any("under the stated ceiling" in p for p in wrong["problems"])


def test_hold_hidden_by_the_detector_is_an_upper_bound(kit, limiter_render):
    """No hold and a 3 ms release: at 80 Hz the trace sees nothing for 12.5 ms after a burst."""
    dry, man = kit
    r = Render(dry, man, synth.lookahead_limiter(dry, FS, lookahead_s=0.0, hold_s=0.0, release_s=0.003,
                                                 latency=LATENCY))
    s80 = r.seg("bursts_80")
    for b in s80["bursts"]:
        f = b["fit1"]
        assert f["hold_upper_bound"] and f["hold_ms"] == pytest.approx(s80["blind_ms"])
        assert f["tau_ms"] == pytest.approx(3.0, rel=0.05)
        # back within 1 dB after 3 * ln 6 = 5.4 ms: hidden, so "12.5 ms or less", not "never left"
        assert b["recover_1db_ms"] == pytest.approx(s80["blind_ms"])
        assert "recover_1db_ms" in b["upper_bounds"]
    s1k = r.seg("bursts_1k")
    for b in s1k["bursts"]:
        assert b["fit1"]["hold_upper_bound"]
        assert b["recover_1db_ms"] == pytest.approx(3.0 * math.log(6.0), abs=0.6)
        assert "recover_1db_ms" not in b["upper_bounds"]
    # a hold the trace can see is not marked
    for b in limiter_render.seg("bursts_80")["bursts"]:
        assert not b["fit1"]["hold_upper_bound"] and not b["upper_bounds"]


def test_release_slower_than_the_gaps(kit):
    """1 s release: the bed never gets back to rest between bursts, the fit must still find 1 s."""
    dry, man = kit
    r = Render(dry, man, synth.lookahead_limiter(dry, FS, lookahead_s=0.002, hold_s=0.010, release_s=1.0,
                                                 latency=LATENCY))
    for b in r.seg("bursts_1k")["bursts"]:
        assert b["gain_pre_db"] < -3.0  # still recovering from the segment before
        assert b["fit1"]["tau_ms"] == pytest.approx(1000.0, rel=0.03)  # was about 840 ms
        assert b["fit1"]["hold_ms"] == pytest.approx(10.0, abs=1.0)
    assert r.seg("dense_bursts")["dense"]["tau_ratio"] == pytest.approx(1.0, abs=0.03)  # was 1.17


def test_settle_time_is_not_a_chance_excursion(limiter_render, clip_render):
    """The 10 ms gain of noise wanders; a late chance excursion must not read as a slow settle (was 355 ms)."""
    lim = limiter_render.seg("noise_step")
    assert lim["settle_up_ms"] <= 25.0  # 5 ms look-ahead, 10 ms frames
    assert 150.0 < lim["settle_down_ms"] < 300.0  # 20 ms hold + 100 ms release from about 5.6 dB
    clip = clip_render.seg("noise_step")
    assert clip["settle_up_ms"] == 0.0 and clip["settle_down_ms"] == 0.0  # memoryless: nothing to settle
