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
from lmx import analysis, io  # noqa: E402
from lmx import compare as cmp_mod  # noqa: E402

SEGS = ["steps_1k", "bursts_1k", "xover_mid", "noise_step", "stereo_link"]
BATCH1 = ["base", "char5", "char10", "truepeak", "softclip", "transient", "stereo", "upward"]
BATCH2 = ["char0", "char2.5", "char7.5", "gain6", "softclipL50", "softclipM", "softclipH", "upward3", "upward6",
          "transient50", "transient200", "stereoT100", "stereoS100", "stereo50", "tp_char10"]

needs_kit = pytest.mark.skipif(
    not (os.access(H.RENDERER, os.X_OK) and os.path.exists(H.KIT_WAV)
         and all(os.path.exists(r.wav) and os.path.exists(r.analysis) for r in H.RENDERS.values())),
    reason="needs the renderer (build-engine), the measurement kit and the reference renders and analyses")


# --- render entries and groups (no audio) ------------------------------------------------

def test_render_entries():
    assert H.RENDER_NAMES == BATCH1 + BATCH2 == list(H.RENDERS)
    changes = {
        "base": {}, "char5": {"character": 5.0}, "char10": {"character": 10.0}, "truepeak": {"truePeak": True},
        "softclip": {"softClipOn": True, "softClipMix": 1.0, "softClipShape": 0},
        "transient": {"punchOn": True, "punch": 1.0},
        "stereo": {"stereoIndTransient": 1.0, "stereoIndSustain": 1.0},
        "upward": {"liftOn": True, "liftDb": 10.0},
        "char0": {"character": 0.0}, "char2.5": {"character": 2.5}, "char7.5": {"character": 7.5},
        "gain6": {"gainDb": 6.0},
        "softclipL50": {"softClipOn": True, "softClipMix": 0.5, "softClipShape": 0},
        "softclipM": {"softClipOn": True, "softClipMix": 1.0, "softClipShape": 1},
        "softclipH": {"softClipOn": True, "softClipMix": 1.0, "softClipShape": 2},
        "upward3": {"liftOn": True, "liftDb": 3.0}, "upward6": {"liftOn": True, "liftDb": 6.0},
        "transient50": {"punchOn": True, "punch": 0.5}, "transient200": {"punchOn": True, "punch": 2.0},
        "stereoT100": {"stereoIndTransient": 1.0, "stereoIndSustain": 0.0},
        "stereoS100": {"stereoIndTransient": 0.0, "stereoIndSustain": 1.0},
        "stereo50": {"stereoIndTransient": 0.5, "stereoIndSustain": 0.5},
        "tp_char10": {"truePeak": True, "character": 10.0},
    }
    common = {"gainDb": 0.0, "outputDb": -0.1, "style": 1, "character": 1.00}
    for i, n in enumerate(H.RENDER_NAMES):
        r = H.RENDERS[n]
        assert r.settings == dict(common, **changes[n]), n
        assert r.analysis_gain_db == (6.0 if n == "gain6" else 0.0), n
        assert r.analysis_gain_db == r.settings["gainDb"], n
        assert os.path.basename(r.analysis) == f"{n}.json"
        assert os.path.basename(r.wav) == f"{i + 1 if i < 8 else i + 2}_{n}.wav"
        assert r[0] == r.wav and r[1] == r.analysis and r[2] is r.settings  # the old triple still indexes
    assert H.HOLDOUT_SETTINGS["character"] == 1.01


def test_groups():
    assert H.GROUPS["core"] == ["base", "char0", "char2.5", "char5", "char7.5", "char10", "gain6", "truepeak",
                                "tp_char10"]
    assert H.GROUPS["softclip"] == ["softclip", "softclipL50", "softclipM", "softclipH"]
    assert H.GROUPS["lift"] == ["upward3", "upward6", "upward"]
    assert H.GROUPS["punch"] == ["transient50", "transient", "transient200"]
    assert H.GROUPS["stereo"] == ["stereo", "stereoT100", "stereoS100", "stereo50"]
    assert H.GROUPS["all"] == H.RENDER_NAMES
    parts = [n for g, v in H.GROUPS.items() if g != "all" for n in v]
    assert sorted(parts) == sorted(H.RENDER_NAMES) and len(parts) == len(set(parts))  # a partition
    assert H._names("@lift,base,upward") == ["upward3", "upward6", "upward", "base"]
    assert H._names(["@punch", "softclip"]) == H.GROUPS["punch"] + ["softclip"]
    assert H._names(None) == H.RENDER_NAMES
    with pytest.raises(KeyError):
        H._names("@nope")
    with pytest.raises(KeyError):
        H._names("nope")
    det = {"renders": {n: {"score": 1.0 if n == "upward" else 0.0} for n in H.GROUPS["lift"]}}
    assert H.group_scores(det) == {"lift": pytest.approx(3 ** -0.5)}


@needs_kit
def test_render_settings_are_renderer_fields():
    known = H.default_settings()
    for n, r in H.RENDERS.items():
        assert set(r.settings) <= set(known), (n, set(r.settings) - set(known))
    assert set(H.HOLDOUT_SETTINGS) <= set(known)
    assert H.render_settings("gain6")["gainDb"] == 6.0 and H.render_settings("base")["character"] == 1.0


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


def _assert_zero(score, det, names):
    assert list(det["renders"]) == names
    assert score == pytest.approx(0.0, abs=1e-9)
    for n, r in det["renders"].items():
        assert r["score"] == pytest.approx(0.0, abs=1e-9), n
        for seg, s in r["segments"].items():
            assert s["score"] == pytest.approx(0.0, abs=1e-9), (n, seg)
            assert s["null_db"] is None or s["null_db"] < -150.0, (n, seg)


@needs_kit
def test_reference_against_itself_scores_zero():
    names = ["base", "softclip", "gain6", "upward3"]
    c = H.crop(SEGS[:3])
    score, det = H.evaluate_wavs({n: c.ref_wavs[n] for n in names}, segments=SEGS[:3], jobs=2)
    _assert_zero(score, det, names)


@needs_kit
def test_new_references_against_themselves_score_zero_full_kit():
    score, det = H.evaluate_wavs({n: H.RENDERS[n].wav for n in BATCH2}, jobs=2)
    _assert_zero(score, det, BATCH2)


@needs_kit
def test_cached_references_agree_with_their_analyses():
    """Each reference, measured by the harness on the full kit, equals reference/analysis/<name>.json."""
    c = H.crop(None)
    man, dry = H._kit(c)
    for n, r in H.RENDERS.items():
        res, _ = H.reference(c, n)
        with open(r.analysis) as f:
            ana = json.load(f)
        assert res["gain_db"] == ana["gain_db"] == r.analysis_gain_db, n
        assert res["makeup_db"] == ana["makeup_db"], n
        assert cmp_mod.compare(res, ana, man)["score"] == 0.0, n
    # gain6 exactly, value for value; measured at gain 0 instead it would not agree
    res, _ = H.reference(c, "gain6")
    with open(H.RENDERS["gain6"].analysis) as f:
        ana = json.load(f)
    assert H.flatten(res["segments"]) == H.flatten(ana["segments"])
    y, _ = io.load_wav(H.RENDERS["gain6"].wav, man.fs)
    only = ["steps_1k", "bursts_1k"]
    at0, _ = analysis.analyze(dry, y, man, H.CEILING_DB, 0.0, only)
    assert cmp_mod.compare(io.to_jsonable(at0), ana, man, only=only)["score"] > 1.0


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
