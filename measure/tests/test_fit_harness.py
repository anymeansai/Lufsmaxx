"""The shared fit harness (measure/fit/harness.py) against compare.py and against itself."""
from __future__ import annotations

import json
import os
import re
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
MEASURE = os.path.dirname(HERE)
FIT = os.path.join(MEASURE, "fit")
if FIT not in sys.path:
    sys.path.insert(0, FIT)

import harness as H  # noqa: E402

SEGS = ["steps_1k", "bursts_1k", "xover_mid", "noise_step", "stereo_link"]

needs_kit = pytest.mark.skipif(
    not (os.access(H.RENDERER, os.X_OK) and os.path.exists(H.KIT_WAV)
         and all(os.path.exists(r[0]) for r in H.RENDERS.values())),
    reason="needs the renderer (build-engine), the measurement kit and the reference renders")


# --- tuning layers (no audio) ------------------------------------------------------------

@needs_kit
def test_layers_and_nesting(tmp_path):
    key = "multiband.crossover.freqHz.1"
    a, b = tmp_path / "a.json", tmp_path / "b.json"
    a.write_text(json.dumps({"_note": "x", "multiband": {"crossover": {"freqHz": [120, 800, 6000]}}}))
    b.write_text(json.dumps({key: 850, "softClip.kneePoly.1": -0.2}))
    flat, settings = H.layered({key: 900}, [str(a), str(b)])
    assert flat[key] == 900 and flat["softClip.kneePoly.1"] == -0.2 and settings == {}
    flat, _ = H.layered(None, [str(a), str(b)])
    assert flat[key] == 850
    flat, _ = H.layered(None, [str(a)])
    assert flat[key] == 800
    nested = H.nested_tuning(flat)
    assert nested["multiband"]["crossover"]["freqHz"] == [120, 800, 6000]
    assert H.flatten(nested) == flat
    with pytest.raises(KeyError):
        H.layered({"multiband.crossover.freqHz.7": 1.0})
    _, settings = H.layered({"settings.character": 3.0})
    assert settings == {"character": 3.0}


@needs_kit
def test_crop_keeps_phase_and_anchors():
    c = H.crop(["bursts_80", "mix"])
    with open(c.manifest_path) as f:
        man = json.load(f)
    names = [s["name"] for s in man["segments"]]
    assert names == ["sync_start", "sweep_low", "bursts_80", "mix"]
    orig = {s["name"]: s["start"] for s in H.kit_manifest().segments}
    for s in man["segments"]:
        assert (orig[s["name"]] - s["start"]) % H.PHASE_PERIOD == 0
    assert c.segments == ["bursts_80", "mix"]


# --- scores ---------------------------------------------------------------------------------

@pytest.fixture(scope="module")
def full_base():
    """Default tuning, render "base", the full kit, uncropped."""
    return H.evaluate({}, ["base"], jobs=1)


@needs_kit
def test_reference_against_itself_scores_zero():
    c = H.crop(SEGS[:3])
    score, det = H.evaluate_wavs({"base": c.ref_wavs["base"], "softclip": c.ref_wavs["softclip"]},
                                 segments=SEGS[:3], jobs=1)
    assert score == pytest.approx(0.0, abs=1e-9)
    for r in det["renders"].values():
        for s in r["segments"].values():
            assert s["score"] == pytest.approx(0.0, abs=1e-9)
            assert s["null_db"] is None or s["null_db"] < -150.0


@needs_kit
def test_default_base_agrees_with_compare_py(full_base, tmp_path):
    score, det = full_base
    out = tmp_path / "base.wav"
    H.render_wav("base", str(out))
    p = subprocess.run([sys.executable, os.path.join(MEASURE, "compare.py"), "--a", f"lmx={out}",
                        "--b", f"ref={H.RENDERS['base'][0]}", "--out", str(tmp_path / "cmp"), "--no-plots"],
                       capture_output=True, text=True)
    assert p.returncode in (0, 2), p.stderr
    ref_score = float(re.findall(r"^score ([-0-9.eE+]+)$", p.stdout, re.M)[-1])
    assert score > 0.0
    assert abs(score - ref_score) <= 0.02 * ref_score, (score, ref_score)
    # with null_weight 1 and no weights the harness score is compare's own
    assert det["renders"]["base"]["score"] == pytest.approx(det["renders"]["base"]["compare_score"], rel=1e-12)


@needs_kit
def test_cropped_agrees_with_uncropped(full_base):
    _, full = full_base
    score, det = H.evaluate({}, ["base"], segments=SEGS, jobs=1)
    fs = full["renders"]["base"]["segments"]
    ref = (sum(fs[s]["score"] ** 2 for s in SEGS) / len(SEGS)) ** 0.5
    assert abs(score - ref) <= 0.05 * ref, (score, ref)
    for s in SEGS:
        a, b = det["renders"]["base"]["segments"][s]["score"], fs[s]["score"]
        assert abs(a - b) <= 0.05 * b + 1e-6, (s, a, b)
