"""Alignment and the dry-render check: delay, polarity, gain, and what a broken export looks like."""
from __future__ import annotations

import numpy as np
import pytest

import synth
from conftest import LATENCY
from lmx import align, measure


def test_pure_delay_gain_and_polarity(kit):
    dry, man = kit
    r = synth.delay_gain(dry, LATENCY + 1, -3.0, polarity=-1)
    info = align.find_delay(dry, r, man)
    assert info["delay_samples"] == LATENCY + 1
    assert info["polarity"] == -1
    assert info["polarity_per_channel"] == [-1, -1]
    assert abs(info["subsample"]) < 0.01
    assert abs(info["drift_samples"]) < 0.01
    assert info["corr"] > 0.999
    assert info["ok"], info["problems"]

    # The output gain is removed through the ceiling: with the right ceiling the limiter's own gain is 0 dB.
    y = align.apply_alignment(r, info["delay_samples"], len(dry), info["polarity"])
    for ceiling, expect in ((0.0, -3.0), (-3.0, 0.0)):
        segs = measure.measure_all(dry, y, man, ceiling_db=ceiling, only=["sync_start", "sweep_low"])["segments"]
        imp, sw = segs["sync_start"], segs["sweep_low"]
        assert imp["offset_samples"] == 0
        assert imp["gain_db"] == pytest.approx(expect, abs=1e-3)
        assert imp["energy_db"] == pytest.approx(expect, abs=1e-3)
        assert imp["pre_ringing_db"] < -150.0 and imp["post_ringing_db"] < -150.0
        assert sw["gain_db"] == pytest.approx(expect, abs=1e-3)
        assert sw["flat"] and sw["max_dev_db"] < 0.01


def test_dry_check_passes_the_test_signal(kit):
    dry, man = kit
    c = align.check_dry(dry, synth.delay_gain(dry, LATENCY, 0.0), man)
    assert c["ok"], c["problems"]
    assert c["delay_samples"] == LATENCY
    assert abs(c["gain_error_db"]) < 1e-4
    assert c["residual_db"] < -120.0
    assert c["side_match"] == pytest.approx(1.0, abs=1e-3)


def test_dry_check_level_error(kit):
    dry, man = kit
    c = align.check_dry(dry, synth.delay_gain(dry, LATENCY, 0.5), man)
    assert not c["ok"]
    assert c["gain_error_db"] == pytest.approx(0.5, abs=1e-3)
    assert any("level is off" in p for p in c["problems"])


def test_dry_check_catches_time_stretch(kit):
    """20 ppm slower: the end impulse is 43 samples later than the start one."""
    dry, man = kit
    c = align.check_dry(dry, synth.stretched(dry, 1.0 + 20e-6), man)
    span = man.segment("sync_end")["start"] - man.segment("sync_start")["start"]
    assert not c["ok"]
    assert c["drift_samples"] == pytest.approx(20e-6 * span, abs=0.5)
    assert c["drift_ppm"] == pytest.approx(20.0, abs=1.0)
    assert any("time-stretched" in p for p in c["problems"])
    assert not any("level is off" in p for p in c["problems"])  # a consequence, not a second fault


def test_dry_check_fraction_of_a_sample(kit):
    dry, man = kit
    c = align.check_dry(dry, synth.delayed(synth.fractional_delay(dry, 0.37), 100), man)
    assert c["delay_samples"] == 100
    assert c["subsample"] == pytest.approx(0.37, abs=0.01)
    assert c["delay_start"] == pytest.approx(100.37, abs=0.02)
    assert c["delay_end"] == pytest.approx(100.37, abs=0.02)
    assert any("fraction of a sample" in p for p in c["problems"])
    assert abs(c["gain_error_db"]) < 0.005  # measured after the fraction is shifted out


def test_dry_check_swapped_channels(kit):
    dry, man = kit
    c = align.check_dry(dry, dry[:, ::-1].copy(), man)
    assert c["side_match"] == pytest.approx(-1.0, abs=0.05)
    assert any("swapped" in p for p in c["problems"])
    assert abs(c["gain_error_db"]) < 1e-3


def test_dry_check_mono_sum(kit):
    dry, man = kit
    mono = np.repeat(np.mean(dry, axis=1, keepdims=True), 2, axis=1)
    c = align.check_dry(dry, mono, man)
    assert abs(c["side_match"]) < 0.1
    assert any("mono" in p for p in c["problems"])
