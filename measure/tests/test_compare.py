"""The comparison and its score, and the two command-line tools end to end."""
from __future__ import annotations

import json
import os

import numpy as np
import pytest

import analyze as analyze_cli
import compare as compare_cli
import synth
from conftest import FS, LATENCY, LIMITER
from lmx import analysis, compare, io

ONLY = ["bursts_1k", "noise_step", "steps_1k"]


@pytest.fixture(scope="session")
def analysed(kit):
    """name -> (result, aligned audio) for three limiters that differ only in release time."""
    dry, man = kit
    out = {}
    for name, rel in (("ref", 0.100), ("near", 0.110), ("far", 0.250)):
        r = synth.lookahead_limiter(dry, FS, latency=LATENCY, **dict(LIMITER, release_s=rel))
        res, aligned = analysis.analyze(dry, r, man, synth.CEILING_DB, only=ONLY)
        out[name] = (io.to_jsonable(res), aligned)
    return out


def test_identical_renders_score_zero(kit, analysed):
    _dry, man = kit
    res, al = analysed["ref"]
    c = compare.compare(res, res, man, al, al)
    assert c["score"] < 1e-9
    for seg in c["segments"].values():
        assert seg["null_db"] <= -199.0
        assert all(t["rms_db"] == 0.0 for t in seg["traces"].values())


def test_score_grows_with_the_difference(kit, analysed):
    _dry, man = kit
    ref, al_ref = analysed["ref"]
    near = compare.compare(analysed["near"][0], ref, man, analysed["near"][1], al_ref)
    far = compare.compare(analysed["far"][0], ref, man, analysed["far"][1], al_ref)
    assert 0.0 < near["score"] < far["score"]
    assert far["score"] > 0.5
    assert far["segments"]["steps_1k"]["score"] < 1e-6  # the static curve does not depend on the release
    b = far["segments"]["bursts_1k"]
    assert near["segments"]["bursts_1k"]["score"] < 0.2 < 0.8 < b["score"]
    assert b["traces"]["gain"]["rms_db"] > 0.5
    assert b["null_db"] > -40.0
    assert near["segments"]["bursts_1k"]["null_db"] < b["null_db"]
    tau = b["scalars"]["bursts[4].fit1.tau_ms"]
    assert tau["a"] == pytest.approx(250.0, rel=0.03) and tau["b"] == pytest.approx(100.0, rel=0.03)
    assert tau["err"] == pytest.approx(10.0 * np.log10(tau["a"] / tau["b"]), abs=0.05)
    # without audio (a stored target) the score uses the measurements only, and still orders them
    near_j = compare.compare(analysed["near"][0], ref)
    far_j = compare.compare(analysed["far"][0], ref)
    assert near_j["segments"]["bursts_1k"]["null_db"] is None
    assert 0.0 < near_j["score"] < far_j["score"]


def test_command_line_tools(kit, tmp_path, capsys):
    dry, man = kit
    dry_path, man_path = str(tmp_path / "dry.wav"), str(tmp_path / "dry.json")
    io.write_wav(dry_path, dry, FS)
    with open(man_path, "w") as f:
        json.dump(man.data, f)
    lim = str(tmp_path / "lim.wav")
    slow = str(tmp_path / "slow.wav")
    io.write_wav(lim, synth.lookahead_limiter(dry, FS, latency=LATENCY, **LIMITER), FS)
    io.write_wav(slow, synth.lookahead_limiter(dry, FS, latency=LATENCY, **dict(LIMITER, release_s=0.25)), FS)
    out = str(tmp_path / "out")
    only = "sync_start,sweep_low,ramp_100,bursts_1k,xover_low"
    rc = analyze_cli.main(["--manifest", man_path, "--dry", dry_path, "--render", f"lim={lim}",
                           "--out", out, "--only", only, "--check-dry", dry_path])
    assert rc == 0
    text = capsys.readouterr().out
    assert "OK: this is the test signal" in text and "bursts_1k" in text
    res = json.load(open(os.path.join(out, "lim.json")))
    assert set(res["segments"]) == set(only.split(","))
    assert res["alignment"]["delay_samples"] == LATENCY
    for what in ("sweep", "static", "bursts_1k", "probe"):
        assert os.path.getsize(os.path.join(out, f"lim-{what}.png")) > 10000

    rc = compare_cli.main(["--manifest", man_path, "--dry", dry_path, "--a", f"slow={slow}",
                           "--b", f"lim={os.path.join(out, 'lim.json')}", "--out", out, "--only", "bursts_1k"])
    assert rc == 0
    text = capsys.readouterr().out
    score = float(text.strip().splitlines()[-1].split()[-1])
    assert score > 1.0
    assert os.path.exists(os.path.join(out, "slow-vs-lim.json"))
    assert os.path.getsize(os.path.join(out, "slow-vs-lim-bursts_1k.png")) > 10000
