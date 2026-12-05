#!/usr/bin/env python3
"""Shared fit harness: render the test signal through LufsMaxx with trial tuning constants and
score the result against the reference renders, the same way compare.py does.

Python:
    import sys; sys.path.insert(0, "measure/fit"); import harness as H
    score, det = H.evaluate({"multiband.crossover.freqHz.1": 900}, ["base", "char5"],
                            segments=["xover_low", "xover_mid", "xover_high"])
    det["renders"]["base"]["segments"]["xover_mid"]      # score, parts, null_db, ...
    det["renders"]["base"]["compare"]["segments"]["xover_mid"]["scalars"]   # every measurement, A vs B
    H.holdout({})                                         # null depth on the hold-out music pair
    score, det = H.evaluate({}, "@softclip")              # a named group of renders (H.GROUPS)
    det["groups"]                                         # {"softclip": RMS of its 4 render scores}

CLI:
    python3 measure/fit/harness.py eval --renders base,char5 [--segments a,b] [--tuning a.json b.json]
                                        [--set path=value ...] [--weight seg=W ...] [--null-weight X]
                                        [--jobs 2] [--summary] [--out details.json]
    python3 measure/fit/harness.py eval --renders @core,@lift --summary
    python3 measure/fit/harness.py holdout [--tuning ...] [--set ...]

Renders: RENDERS holds the 23 reference renders of the kit (batch 1: 8, batch 2: 15), each a Render
(wav, analysis, settings, analysis_gain_db). `settings` are LufsMaxx settings (renderer field names,
--print-settings) on top of the renderer's defaults; every kit render is Gain 0, Output -0.10,
Style Balanced, Character 1.00 unless its entry says otherwise (the hold-out pair is Character
1.01). `analysis_gain_db` is the input gain both sides are measured with, as analyze.py --gain-db
(6 for gain6, else 0). GROUPS names render groups (core, softclip, lift, punch, stereo, all); give
"@name" wherever render names are taken.

Tuning layers (later wins): the renderer's defaults (--print-tuning) < the tuning files given, in
order (`files=` / --tuning; e.g. measure/fit/fitted-*.json) < the trial overrides. Since the fit is
baked in (measure/fit/bake.py), the renderer's defaults ARE the fitted tuning; give
measure/fit/struct-defaults.json as the first file to start from the generic struct defaults. A tuning file is
one JSON object: dotted tunable paths as --list-tunables prints them ("softClip.kneePoly.3": 0.1),
nested objects like --print-tuning, or a mix; top-level keys starting with "_" are notes and are
ignored. Unknown paths raise KeyError. An override "settings.<field>" changes that LufsMaxx setting
in every render instead (for experiments only).

Cropping: with `segments`, the kit is cut down to those segments, each with 1 s (up to 1.34 s) of
the original signal before it (so the limiter arrives in the state it has in the full render) and
0.25 s after. Each chunk keeps its sample position modulo 16384, so the engine's hop-based analysis
sees the same frames as in the full render.
The opening sync impulse and sweep (first 3 s, below threshold) always come along: alignment needs
them, exactly as in a full analysis. Chunks are joined with 5 ms fades in the pre/post-roll. The
reference renders are cut at the same places. Crops, reference measurements and the aligned
reference audio are cached on disk under measure/fit/.cache (LMX_FIT_CACHE), keyed by the input
files, the analysis gain and the lmx source, so each is computed once for all fitters. A crop's
key depends only on the kit and its segments; each reference is cut into it on its own.

Scoring: lmx.compare.compare on each render (null depths included), then
  segment score = sqrt(sum_k w_k part_k^2 / sum_k w_k), parts traces/scalars/null, w_null = null_weight
  render score  = sqrt(sum_s w_s seg_s^2 / sum_s w_s), w_s from `weights` (default 1)
  overall       = sqrt(sum_r w_r render_r^2 / sum_r w_r), w_r from `render_weights` (default 1)
With null_weight 1 and no weights, a render's score is exactly compare.py's score.
"""
from __future__ import annotations

import os

for _v in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS"):
    os.environ.setdefault(_v, "1")  # 4 shared cores: one thread per worker

import argparse  # noqa: E402
import atexit  # noqa: E402
import collections  # noqa: E402
import concurrent.futures as cf  # noqa: E402
import copy  # noqa: E402
import difflib  # noqa: E402
import functools  # noqa: E402
import glob  # noqa: E402
import hashlib  # noqa: E402
import json  # noqa: E402
import math  # noqa: E402
import multiprocessing as mp  # noqa: E402
import shutil  # noqa: E402
import subprocess  # noqa: E402
import sys  # noqa: E402
import tempfile  # noqa: E402
import time  # noqa: E402
from dataclasses import dataclass, field  # noqa: E402
from typing import NamedTuple  # noqa: E402

import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
MEASURE = os.path.dirname(HERE)
ROOT = os.path.dirname(MEASURE)
if MEASURE not in sys.path:
    sys.path.insert(0, MEASURE)

from lmx import align, analysis, dsp, io  # noqa: E402
from lmx import compare as cmp_mod  # noqa: E402

RENDERER = os.environ.get("LMX_RENDERER", os.path.join(ROOT, "build-engine", "tools", "lufsmaxx-render"))
KIT_WAV = os.path.join(ROOT, "measurement-kit", "LufsMaxx-test-48k.wav")
KIT_JSON = os.path.join(ROOT, "measurement-kit", "LufsMaxx-test-48k.json")
REF = os.path.join(ROOT, "reference")
CACHE_DIR = os.environ.get("LMX_FIT_CACHE", os.path.join(HERE, ".cache"))
TMP_DIR = os.environ.get("LMX_FIT_TMP") or None  # None: the system temp dir

CEILING_DB = -0.1
GAIN_DB = 0.0  # analysis gain of a render entry that does not set one
PREROLL_S = 1.0
POSTROLL_S = 0.25
EDGE_FADE_S = 0.005
ANCHORS = ("sync_start", "sweep_low")  # always in a crop: alignment reads them
# Every chunk keeps its position modulo this many samples. The engine's analysis decisions fall on
# hop boundaries counted from the stream start (hop = frame/4, frame a power of two <= 16384), so
# a chunk moved by anything else is analysed in other frames and limited differently.
PHASE_PERIOD = 16384
CROP_VERSION = 3  # 3: the crop key no longer depends on the reference renders (each is cut on its own)
MEMO_SIZE = 64

# Every kit render: Gain 0, Output -0.10, Style Balanced, Character 1.00, everything else off.
COMMON_SETTINGS = {"gainDb": 0.0, "outputDb": -0.1, "style": 1, "character": 1.00}


class Render(NamedTuple):
    """One reference render of the kit. Indexes 0..2 are the old (wav, analysis, settings) triple."""

    wav: str                 # the reference render
    analysis: str            # its analysis (analyze.py) in reference/analysis
    settings: dict           # LufsMaxx settings (renderer field names) on top of the renderer's defaults
    analysis_gain_db: float  # input gain both sides are measured with (analyze.py --gain-db)


def _render_entry(wav: str, ana: str, analysis_gain_db: float = GAIN_DB, **specific) -> Render:
    s = dict(COMMON_SETTINGS)
    s.update(specific)
    return Render(os.path.join(REF, "renders", wav), os.path.join(REF, "analysis", ana), s, float(analysis_gain_db))


RENDERS: dict[str, Render] = {
    # batch 1
    "base": _render_entry("1_base.wav", "base.json"),
    "char5": _render_entry("2_char5.wav", "char5.json", character=5.0),
    "char10": _render_entry("3_char10.wav", "char10.json", character=10.0),
    "truepeak": _render_entry("4_truepeak.wav", "truepeak.json", truePeak=True),
    "softclip": _render_entry("5_softclip.wav", "softclip.json", softClipOn=True, softClipMix=1.0, softClipShape=0),
    "transient": _render_entry("6_transient.wav", "transient.json", punchOn=True, punch=1.0),
    "stereo": _render_entry("7_stereo.wav", "stereo.json", stereoIndTransient=1.0, stereoIndSustain=1.0),
    "upward": _render_entry("8_upward.wav", "upward.json", liftOn=True, liftDb=10.0),
    # batch 2
    "char0": _render_entry("10_char0.wav", "char0.json", character=0.0),
    "char2.5": _render_entry("11_char2.5.wav", "char2.5.json", character=2.5),
    "char7.5": _render_entry("12_char7.5.wav", "char7.5.json", character=7.5),
    "gain6": _render_entry("13_gain6.wav", "gain6.json", analysis_gain_db=6.0, gainDb=6.0),
    "softclipL50": _render_entry("14_softclipL50.wav", "softclipL50.json", softClipOn=True, softClipMix=0.5,
                                 softClipShape=0),
    "softclipM": _render_entry("15_softclipM.wav", "softclipM.json", softClipOn=True, softClipMix=1.0,
                               softClipShape=1),
    "softclipH": _render_entry("16_softclipH.wav", "softclipH.json", softClipOn=True, softClipMix=1.0,
                               softClipShape=2),
    "upward3": _render_entry("17_upward3.wav", "upward3.json", liftOn=True, liftDb=3.0),
    "upward6": _render_entry("18_upward6.wav", "upward6.json", liftOn=True, liftDb=6.0),
    "transient50": _render_entry("19_transient50.wav", "transient50.json", punchOn=True, punch=0.5),
    "transient200": _render_entry("20_transient200.wav", "transient200.json", punchOn=True, punch=2.0),
    "stereoT100": _render_entry("21_stereoT100.wav", "stereoT100.json", stereoIndTransient=1.0,
                                stereoIndSustain=0.0),
    "stereoS100": _render_entry("22_stereoS100.wav", "stereoS100.json", stereoIndTransient=0.0,
                                stereoIndSustain=1.0),
    "stereo50": _render_entry("23_stereo50.wav", "stereo50.json", stereoIndTransient=0.5, stereoIndSustain=0.5),
    "tp_char10": _render_entry("24_tp_char10.wav", "tp_char10.json", truePeak=True, character=10.0),
}
RENDER_NAMES = list(RENDERS)

# Named render groups for the fitters: evaluate(renders="@core") or renders=GROUPS["core"].
GROUPS: dict[str, list[str]] = {
    "core": ["base", "char0", "char2.5", "char5", "char7.5", "char10", "gain6", "truepeak", "tp_char10"],
    "softclip": ["softclip", "softclipL50", "softclipM", "softclipH"],
    "lift": ["upward3", "upward6", "upward"],
    "punch": ["transient50", "transient", "transient200"],
    "stereo": ["stereo", "stereoT100", "stereoS100", "stereo50"],
    "all": list(RENDER_NAMES),
}

HOLDOUT_DRY = os.path.join(REF, "pair1_dry.wav")
HOLDOUT_REF = os.path.join(REF, "pair1_ref.wav")
# The hold-out music pair was made at Character 1.01 (the kit renders at 1.00).
HOLDOUT_SETTINGS = dict(COMMON_SETTINGS, character=1.01, softClipOn=True, softClipMix=0.47, softClipShape=0,
                        punchOn=True, punch=0.40, stereoIndTransient=0.35, stereoIndSustain=0.0, liftOn=False)


def group(name: str) -> list[str]:
    """The render names of GROUPS[name] (a copy)."""
    if name not in GROUPS:
        raise KeyError(f"unknown render group '{name}'; known: {', '.join(GROUPS)}")
    return list(GROUPS[name])


def group_scores(det: dict, groups=None) -> dict:
    """{group: RMS of its render scores} for every group (default: all of GROUPS) whose renders all are in det."""
    per = det["renders"]
    out = {}
    for g in (groups or GROUPS):
        names = group(g)
        if names and all(n in per for n in names):
            out[g] = math.sqrt(sum(per[n]["score"] ** 2 for n in names) / len(names))
    return out


# ---------------------------------------------------------------------------------------------
# tuning and settings
# ---------------------------------------------------------------------------------------------

@functools.lru_cache(maxsize=None)
def _renderer_json(flag: str) -> dict:
    p = subprocess.run([RENDERER, flag], capture_output=True, text=True)
    if p.returncode:
        raise RuntimeError(f"{RENDERER} {flag} failed: {p.stderr.strip()}")
    return json.loads(p.stdout)


def default_tuning() -> dict:
    """The renderer's default tuning, nested as --print-tuning prints it (a fresh copy)."""
    return copy.deepcopy(_renderer_json("--print-tuning"))


def tunables() -> dict:
    """Every tunable with its default: {"dotted.path": value}, as --list-tunables prints it."""
    return dict(_renderer_json("--list-tunables"))


def default_settings() -> dict:
    return dict(_renderer_json("--print-settings"))


def flatten(obj, prefix: str = "") -> dict:
    """Nested dicts/lists (or already dotted keys, or a mix) -> {"a.b.0": value}. Top-level "_" keys dropped."""
    out = {}

    def walk(v, p):
        if isinstance(v, dict):
            for k, w in v.items():
                if not p and str(k).startswith("_"):
                    continue
                walk(w, f"{p}.{k}" if p else str(k))
        elif isinstance(v, (list, tuple)):
            for i, w in enumerate(v):
                walk(w, f"{p}.{i}")
        else:
            out[p] = v

    walk(obj, prefix)
    return out


def load_tuning_file(path: str) -> dict:
    """A tuning file as {"dotted.path": value} (see the module text for the format)."""
    with open(path) as f:
        return flatten(json.load(f))


def fitted_files() -> list[str]:
    """measure/fit/fitted-*.json in name order (handy for `files=`)."""
    return sorted(glob.glob(os.path.join(HERE, "fitted-*.json")))


def save_fitted(path: str, overrides: dict, **notes) -> None:
    """Write a tuning file: notes as "_<key>", then the dotted overrides (validated)."""
    tun, _ = layered(overrides)
    known = tunables()
    data = {f"_{k}": v for k, v in notes.items()}
    data.update({k: overrides[k] for k in sorted(overrides) if k in known})
    _atomic_write_text(path, json.dumps(io.to_jsonable(data), indent=1) + "\n")


def _check_keys(flat: dict, where: str) -> None:
    known = tunables()
    bad = [k for k in flat if k not in known and not k.startswith("settings.")]
    if bad:
        hints = {k: difflib.get_close_matches(k, known, 1) for k in bad}
        raise KeyError(f"{where}: unknown tunable(s): " +
                       ", ".join(f"{k}" + (f" (did you mean {h[0]}?)" if h else "") for k, h in hints.items()))


def layered(overrides: dict | None = None, files=None) -> tuple[dict, dict]:
    """(full flat tuning, settings overrides): defaults < files in order < overrides."""
    flat = tunables()
    settings = {}
    layers = [(p, load_tuning_file(p)) for p in (files or [])]
    layers.append(("overrides", flatten(overrides or {})))
    for where, layer in layers:
        _check_keys(layer, where)
        for k, v in layer.items():
            if k.startswith("settings."):
                settings[k[len("settings."):]] = v
            else:
                flat[k] = v
    return flat, settings


def nested_tuning(flat: dict) -> dict:
    """The renderer's nested tuning JSON with every value of `flat` set."""
    t = default_tuning()
    for path, v in flat.items():
        parts = path.split(".")
        node = t
        for p in parts[:-1]:
            node = node[int(p)] if isinstance(node, list) else node[p]
        last = parts[-1]
        if isinstance(node, list):
            node[int(last)] = v
        else:
            node[last] = v
    return t


def changed(flat: dict) -> dict:
    """The entries of a full flat tuning that differ from the defaults."""
    d = tunables()
    return {k: v for k, v in sorted(flat.items()) if d.get(k) != v}


def render_settings(name: str, extra: dict | None = None) -> dict:
    """Full LufsMaxx settings for one of RENDERS (renderer defaults < RENDERS[name] < extra)."""
    s = default_settings()
    s.update(RENDERS[name].settings)
    s.update(extra or {})
    return s


# ---------------------------------------------------------------------------------------------
# files and caches
# ---------------------------------------------------------------------------------------------

def _atomic_write_text(path: str, text: str) -> None:
    tmp = f"{path}.tmp-{os.getpid()}"
    with open(tmp, "w") as f:
        f.write(text)
    os.replace(tmp, path)


def _atomic_write_wav(path: str, x: np.ndarray, fs: int) -> None:
    tmp = f"{path}.tmp-{os.getpid()}.wav"
    io.write_wav(tmp, x, fs)
    os.replace(tmp, path)


def _atomic_save_npy(path: str, x: np.ndarray) -> None:
    tmp = f"{path}.tmp-{os.getpid()}.npy"
    np.save(tmp, x)
    os.replace(tmp, path)


def _stat(path: str) -> list:
    st = os.stat(path)
    return [os.path.abspath(path), st.st_size, st.st_mtime_ns]


@functools.lru_cache(maxsize=None)
def lmx_hash() -> str:
    """Hash of the lmx measurement code: cached measurements are redone when it changes."""
    h = hashlib.sha1()
    for p in sorted(glob.glob(os.path.join(MEASURE, "lmx", "*.py"))):
        with open(p, "rb") as f:
            h.update(os.path.basename(p).encode() + f.read())
    return h.hexdigest()[:10]


@functools.lru_cache(maxsize=None)
def kit_manifest() -> io.Manifest:
    return io.load_manifest(KIT_JSON)


def all_segments() -> list[str]:
    return kit_manifest().names()


@dataclass
class Crop:
    """A (possibly cut-down) test kit and the matching reference renders."""

    key: str
    dir: str
    kit_wav: str
    manifest_path: str
    segments: list           # the segments measured (manifest order)
    ref_wavs: dict           # render name -> reference wav for this kit (every one exists)
    intervals: list = field(default_factory=list)  # [[src_start, src_end, dst_start], ...]; empty = full kit
    full: bool = False
    ref_keys: dict = field(default_factory=dict)   # render name -> key of its cached measurement on this kit


def analysis_gain(name: str) -> float:
    """The input gain (dB) both sides of render `name` are measured with (analyze.py --gain-db)."""
    return float(RENDERS[name].analysis_gain_db)


@functools.lru_cache(maxsize=None)
def _ref_delay_cached(name: str, wav: str, ana_stat: tuple | None) -> int:
    if ana_stat is not None:
        try:
            with open(ana_stat[0]) as f:
                return int(json.load(f)["alignment"]["delay_samples"])
        except (OSError, KeyError, ValueError):
            pass
    man = kit_manifest()
    dry, _ = io.load_wav(KIT_WAV, man.fs)
    y, _ = io.load_wav(wav, man.fs)
    return int(align.find_delay(dry, y, man)["delay_samples"])


def _ref_delay(name: str) -> int:
    """Whole-sample delay of a reference render against the kit (from its precomputed analysis)."""
    r = RENDERS[name]
    try:
        ana = tuple(_stat(r.analysis))
    except OSError:
        ana = None
    return _ref_delay_cached(name, r.wav, ana)


def _ref_key(name: str, full: bool) -> str:
    """Key of a reference render's measurement: its file, (in a crop) the delay it is cut with, its gain."""
    r = RENDERS[name]
    spec = {"wav": _stat(r.wav), "gain": analysis_gain(name)}
    if not full:
        spec["delay"] = _ref_delay(name)
    return hashlib.sha1(json.dumps(spec, sort_keys=True).encode()).hexdigest()[:8]


def _full_crop() -> Crop:
    d = os.path.join(CACHE_DIR, "full")
    os.makedirs(d, exist_ok=True)
    return Crop("full", d, KIT_WAV, KIT_JSON, all_segments(), {n: RENDERS[n].wav for n in RENDERS}, [], True,
                {n: _ref_key(n, True) for n in RENDERS})


def _norm_segments(segments) -> list[str] | None:
    if segments is None:
        return None
    if isinstance(segments, str):
        segments = [segments]
    names = [s.strip() for item in segments for s in str(item).split(",") if s.strip()]
    man = kit_manifest()
    for n in names:
        man.segment(n)  # KeyError lists the valid names
    keep = set(names)
    return [n for n in man.names() if n in keep]


def _cut_ref(c: Crop, name: str) -> None:
    """Cut reference render `name` the way kit `c` is cut (into c.ref_wavs[name]) unless it is there."""
    path = c.ref_wavs[name]
    if c.full or os.path.exists(path):
        return
    fs = kit_manifest().fs
    y, _ = io.load_wav(RENDERS[name].wav, fs)
    k = _ref_delay(name)
    pos = max((b - a + dst for a, b, dst in c.intervals), default=0)
    r = np.zeros((pos, y.shape[1]))
    for a, b, dst in c.intervals:
        lo, hi = max(a + k, 0), min(b + k, len(y))
        if hi > lo:
            r[dst + lo - (a + k):dst + hi - (a + k)] = y[lo:hi]
    _atomic_write_wav(path, r, fs)


_CROP_MEMO: dict = {}


def crop(segments=None) -> Crop:
    """The kit cut down to `segments` (plus the alignment anchors), and each reference cut the same way.

    Built once and cached on disk (the kit by its segments, each reference cut by its own file, so
    adding a render to RENDERS keeps every crop). None (or every segment) is the full kit, uncut.
    """
    segs = _norm_segments(segments)
    man = kit_manifest()
    memo_key = (None if segs is None else tuple(segs), repr(sorted(RENDERS.items())))
    if memo_key in _CROP_MEMO:
        return _CROP_MEMO[memo_key]
    if segs is None or len(segs) == len(man.names()):
        c = _full_crop()
    else:
        c = _build_crop(segs)
        for n in RENDERS:
            _cut_ref(c, n)
    _CROP_MEMO[memo_key] = c
    return c


def _build_crop(segs: list) -> Crop:
    """The kit cut down to `segs` (cached on disk); the references are cut by _cut_ref."""
    man = kit_manifest()
    fs = man.fs
    spec = {"v": CROP_VERSION, "segments": segs, "pre": PREROLL_S, "post": POSTROLL_S, "fade": EDGE_FADE_S,
            "period": PHASE_PERIOD,
            "anchors": list(ANCHORS), "kit": _stat(KIT_WAV), "manifest": _stat(KIT_JSON)}
    key = hashlib.sha1(json.dumps(spec, sort_keys=True).encode()).hexdigest()[:12]
    d = os.path.join(CACHE_DIR, f"crop-{key}")
    mpath = os.path.join(d, "kit.json")
    ref_keys = {n: _ref_key(n, False) for n in RENDERS}
    ref_wavs = {n: os.path.join(d, f"ref-{n}-{ref_keys[n]}.wav") for n in RENDERS}
    if os.path.exists(mpath):
        with open(mpath) as f:
            data = json.load(f)
        return Crop(key, d, os.path.join(d, "kit.wav"), mpath, segs, ref_wavs, data["crop"]["intervals"],
                    False, ref_keys)
    os.makedirs(d, exist_ok=True)

    wanted = [s for s in man.segments if s["name"] in set(segs) | set(ANCHORS)]
    pre, post = int(round(PREROLL_S * fs)), int(round(POSTROLL_S * fs))
    spans = sorted((max(0, s["start"] - pre), min(man.frames, s["start"] + s["length"] + post)) for s in wanted)
    merged = []
    for a, b in spans:
        if merged and a <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b])
    intervals, pos = [], 0
    for a, b in merged:
        if intervals:
            a -= (a - pos) % PHASE_PERIOD  # start earlier (longer pre-roll) to keep the phase
            if a <= intervals[-1][1]:      # reaches the previous chunk: one contiguous chunk
                pos += b - intervals[-1][1]
                intervals[-1][1] = b
                continue
        intervals.append([a, b, pos])
        pos += b - a

    def shift(src: int) -> int:
        for a, b, dst in intervals:
            if a <= src < b:
                return dst + src - a
        raise ValueError(f"sample {src} is not in the crop")

    dry, _ = io.load_wav(KIT_WAV, fs)
    nf = int(round(EDGE_FADE_S * fs))
    ramp = 0.5 - 0.5 * np.cos(np.pi * (np.arange(nf) + 0.5) / nf)
    out = np.zeros((pos, dry.shape[1]))
    for a, b, dst in intervals:
        chunk = dry[a:b].copy()
        if a > 0:
            chunk[:nf] *= ramp[:, None]
        if b < man.frames:
            chunk[-nf:] *= ramp[::-1, None]
        out[dst:dst + b - a] = chunk
    _atomic_write_wav(os.path.join(d, "kit.wav"), out, fs)
    data = copy.deepcopy(man.data)
    data["segments"] = [dict(s, start=shift(s["start"])) for s in wanted]
    data["frames"] = pos
    data["seconds"] = pos / fs
    data["crop"] = {"source": KIT_WAV, "segments": segs, "anchors": list(ANCHORS), "intervals": intervals,
                    "preroll_s": PREROLL_S, "postroll_s": POSTROLL_S, "edge_fade_s": EDGE_FADE_S}
    _atomic_write_text(mpath, json.dumps(data, indent=1) + "\n")  # last: its presence marks the kit done
    return Crop(key, d, os.path.join(d, "kit.wav"), mpath, segs, ref_wavs, intervals, False, ref_keys)


_KIT_MEMO: dict = {}
_REF_MEMO: dict = {}


def _kit(c: Crop) -> tuple[io.Manifest, np.ndarray]:
    if c.key not in _KIT_MEMO:
        man = io.load_manifest(c.manifest_path)
        dry, _ = io.load_wav(c.kit_wav, man.fs)
        _KIT_MEMO[c.key] = (man, dry)
    return _KIT_MEMO[c.key]


def _ref_paths(c: Crop, name: str) -> tuple[str, str]:
    stem = os.path.join(c.dir, f"ref-{name}-{c.ref_keys[name]}-{lmx_hash()}")
    return stem + ".analysis.json", stem + ".aligned.npy"


def _ref_cached(c: Crop, name: str) -> bool:
    return all(os.path.exists(p) for p in _ref_paths(c, name))


def _prepare_ref(c: Crop, name: str, gain_db: float) -> None:
    """Measure one reference render on this kit (input gain gain_db) and save the result and its aligned audio."""
    if _ref_cached(c, name):
        return
    man, dry = _kit(c)
    y, _ = io.load_wav(c.ref_wavs[name], man.fs)
    res, aligned = analysis.analyze(dry, y, man, CEILING_DB, gain_db, None if c.full else c.segments)
    res["name"], res["file"] = name, os.path.abspath(c.ref_wavs[name])
    jpath, npath = _ref_paths(c, name)
    _atomic_save_npy(npath, np.ascontiguousarray(aligned, dtype=np.float64))
    _atomic_write_text(jpath, json.dumps(io.to_jsonable(res)) + "\n")


def reference(c: Crop, name: str, gain_db: float | None = None) -> tuple[dict, np.ndarray]:
    """(analysis result, aligned audio) of one reference render on kit `c` (cached on disk and in memory).

    gain_db: the analysis gain, None = the render entry's (analysis_gain(name)). Workers pass the one
    the task was made with; the cache key c.ref_keys[name] already holds it.
    """
    k = (c.key, name, c.ref_keys[name], lmx_hash())
    if k not in _REF_MEMO:
        _prepare_ref(c, name, analysis_gain(name) if gain_db is None else gain_db)
        jpath, npath = _ref_paths(c, name)
        with open(jpath) as f:
            res = json.load(f)
        _REF_MEMO[k] = (res, np.load(npath, mmap_mode="r"))
    return _REF_MEMO[k]


# ---------------------------------------------------------------------------------------------
# rendering, measuring, scoring
# ---------------------------------------------------------------------------------------------

def render_file(in_wav: str, out_wav: str, tuning: dict, settings: dict) -> dict:
    """Run lufsmaxx-render. `tuning` nested (see nested_tuning), `settings` full. Returns its stdout JSON."""
    tmp = tempfile.mkdtemp(prefix="lmxfit-", dir=TMP_DIR)
    try:
        tj, sj = os.path.join(tmp, "tuning.json"), os.path.join(tmp, "settings.json")
        with open(tj, "w") as f:
            json.dump(io.to_jsonable(tuning), f)
        with open(sj, "w") as f:
            json.dump(io.to_jsonable(settings), f)
        p = subprocess.run([RENDERER, "--in", in_wav, "--out", out_wav, "--tuning", tj, "--settings", sj, "--quiet"],
                           capture_output=True, text=True)
        if p.returncode:
            raise RuntimeError(f"lufsmaxx-render failed ({p.returncode}): {p.stderr.strip() or p.stdout.strip()}")
        lines = [ln for ln in p.stdout.splitlines() if ln.strip().startswith("{")]
        return json.loads(lines[-1]) if lines else {}
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def _render_array(in_wav: str, tuning: dict, settings: dict, fs: int) -> tuple[np.ndarray, dict]:
    tmp = tempfile.mkdtemp(prefix="lmxfit-", dir=TMP_DIR)
    try:
        out = os.path.join(tmp, "out.wav")
        info = render_file(in_wav, out, tuning, settings)
        y, _ = io.load_wav(out, fs)
        return y, info
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def render_wav(name: str, out_wav: str, overrides: dict | None = None, files=None, segments=None) -> dict:
    """Render the kit (or its crop for `segments`) as RENDERS[name] with the layered tuning into out_wav."""
    flat, extra = layered(overrides, files)
    return render_file(crop(segments).kit_wav, out_wav, nested_tuning(flat), render_settings(name, extra))


def _trial(task: dict) -> dict:
    """Worker: render (or load) one trial, measure it and compare it with its reference."""
    t0 = time.time()
    c = Crop(**task["crop"])
    man, dry = _kit(c)
    if task.get("wav"):
        y, _ = io.load_wav(task["wav"], man.fs)
        info = {"wav": task["wav"]}
    else:
        y, info = _render_array(c.kit_wav, task["tuning"], task["settings"], man.fs)
    t1 = time.time()
    only = None if c.full else c.segments
    gain = float(task["gain_db"])
    res, aligned = analysis.analyze(dry, y, man, CEILING_DB, gain, only)
    res = io.to_jsonable(res)
    ref_res, ref_al = reference(c, task["name"], gain)
    out = cmp_mod.compare(res, ref_res, man, aligned, ref_al, only=only)
    return {"name": task["name"], "compare": out, "problems": res.get("problems", []), "render_info": info,
            "result": res if task.get("keep_result") else None,
            "seconds": {"render": t1 - t0, "measure": time.time() - t1, "total": time.time() - t0}}


def _prep_task(task: dict) -> None:
    _prepare_ref(Crop(**task["crop"]), task["name"], float(task["gain_db"]))


_POOL = None
_POOL_JOBS = 0


def _shutdown_pool() -> None:
    global _POOL, _POOL_JOBS
    if _POOL is not None:
        _POOL.shutdown(wait=True, cancel_futures=True)
    _POOL, _POOL_JOBS = None, 0


atexit.register(_shutdown_pool)


def _run(fn, tasks: list, jobs: int) -> list:
    """fn over tasks, in a persistent pool of `jobs` forked workers (inline when jobs <= 1 or one task)."""
    global _POOL, _POOL_JOBS
    if jobs <= 1 or len(tasks) <= 1:
        return [fn(t) for t in tasks]
    if _POOL is None or _POOL_JOBS != jobs:
        _shutdown_pool()
        _POOL = cf.ProcessPoolExecutor(max_workers=jobs, mp_context=mp.get_context("fork"))
        _POOL_JOBS = jobs
    try:
        return list(_POOL.map(fn, tasks))
    except cf.process.BrokenProcessPool:
        _shutdown_pool()
        raise


def _names(renders) -> list[str]:
    """Render names from a list or "a,b" string; "@group" stands for GROUPS[group]. None = all. No repeats."""
    if renders is None:
        return list(RENDER_NAMES)
    if isinstance(renders, str):
        renders = [renders]
    names = []
    for item in renders:
        for s in str(item).split(","):
            s = s.strip()
            if not s:
                continue
            for n in (group(s[1:]) if s.startswith("@") else [s]):
                if n not in RENDERS:
                    raise KeyError(f"unknown render '{n}'; known: {', '.join(RENDER_NAMES)} "
                                   f"(groups: {', '.join('@' + g for g in GROUPS)})")
                if n not in names:
                    names.append(n)
    return names


def _crop_dict(c: Crop) -> dict:
    return {"key": c.key, "dir": c.dir, "kit_wav": c.kit_wav, "manifest_path": c.manifest_path,
            "segments": list(c.segments), "ref_wavs": dict(c.ref_wavs), "intervals": c.intervals, "full": c.full,
            "ref_keys": dict(c.ref_keys)}


def rescore(cmp_out: dict, render: str = "", weights: dict | None = None, null_weight: float = 1.0) -> dict:
    """Score one render's compare output with segment weights and a weight for the null part.

    weights: {segment: w} or {"render:segment": w} (the latter wins). Returns
    {"score", "segments": {seg: {"score", "parts", "weight", "null_db", "null_db_per_channel", "level_diff_db"}}}.
    """
    weights = weights or {}
    pw = dict(cmp_mod.PART_WEIGHTS, null=float(null_weight))
    segs, tot, wtot = {}, 0.0, 0.0
    for name, s in cmp_out["segments"].items():
        parts = s["score_parts"]
        ws = sum(pw[k] for k in parts)
        sc = math.sqrt(sum(pw[k] * v * v for k, v in parts.items()) / ws) if ws > 0 else 0.0
        w = float(weights.get(f"{render}:{name}", weights.get(name, 1.0)))
        tot += w * sc * sc
        wtot += w
        segs[name] = {"score": sc, "parts": parts, "weight": w, "null_db": s.get("null_db"),
                      "null_db_per_channel": s.get("null_db_per_channel"), "level_diff_db": s.get("level_diff_db")}
    return {"score": math.sqrt(tot / wtot) if wtot > 0 else 0.0, "segments": segs}


_MEMO: collections.OrderedDict = collections.OrderedDict()


def _evaluate_tasks(tasks: list, c: Crop, jobs: int, memo: bool) -> dict:
    """Run trial tasks (with memo), first making sure every needed reference is measured. -> {name: raw}."""
    missing = [t for t in tasks if not _ref_cached(c, t["name"])]
    if missing:
        _run(_prep_task, [{"crop": _crop_dict(c), "name": t["name"], "gain_db": t["gain_db"]} for t in missing], jobs)
    raw, todo = {}, []
    for t in tasks:
        key = hashlib.sha1(json.dumps(io.to_jsonable({k: v for k, v in t.items() if k != "crop"})
                                      | {"c": c.key, "ref": c.ref_keys[t["name"]]},
                                      sort_keys=True).encode()).hexdigest()
        t["_key"] = key
        if memo and key in _MEMO:
            _MEMO.move_to_end(key)
            raw[t["name"]] = _MEMO[key]
        else:
            todo.append(t)
    for t, r in zip(todo, _run(_trial, [{k: v for k, v in t.items() if k != "_key"} for t in todo], jobs)):
        raw[t["name"]] = r
        if memo and not t.get("wav"):
            _MEMO[t["_key"]] = r
            while len(_MEMO) > MEMO_SIZE:
                _MEMO.popitem(last=False)
    return raw


def _assemble(raw: dict, names: list, weights, null_weight, render_weights) -> tuple[float, dict]:
    render_weights = render_weights or {}
    out, tot, wtot = {}, 0.0, 0.0
    for n in names:
        r = raw[n]
        sc = rescore(r["compare"], n, weights, null_weight)
        worst = sorted(((seg, p, s["a"], s["b"], s["err"]) for seg, e in r["compare"]["segments"].items()
                        for p, s in e["scalars"].items()), key=lambda x: -abs(x[4]))[:10]
        out[n] = {"score": sc["score"], "compare_score": r["compare"]["score"], "segments": sc["segments"],
                  "worst": [{"segment": a, "path": p, "a": va, "b": vb, "err": e} for a, p, va, vb, e in worst],
                  "problems": r["problems"], "render_info": r["render_info"], "seconds": r["seconds"],
                  "compare": r["compare"], "result": r.get("result")}
        w = float(render_weights.get(n, 1.0))
        tot += w * sc["score"] ** 2
        wtot += w
    return (math.sqrt(tot / wtot) if wtot > 0 else 0.0), out


def evaluate(overrides: dict | None = None, renders=None, segments=None, weights: dict | None = None,
             null_weight: float = 1.0, jobs: int = 2, files=None, render_weights: dict | None = None,
             keep_result: bool = False, memo: bool = True) -> tuple[float, dict]:
    """Render `renders` with the layered tuning, measure `segments` and score them against the references.

    overrides       {"dotted.path": value} on top of `files` (tuning files, in order) on top of the defaults
    renders         names from RENDERS (list or "a,b"; "@core" = GROUPS["core"]); None = all 23
    segments        segment names (list or "a,b"); None = the full kit, uncut
    weights         {segment: w} or {"render:segment": w}; default 1
    null_weight     weight of the null part in each segment score (compare.py uses 1)
    jobs            renders (and their measurement) run in parallel, at most this many
    render_weights  {render: w} for the overall score; default 1
    keep_result     also return each trial's full analysis (details["renders"][n]["result"])
    memo            reuse results of identical trials within this process

    Returns (score, details): details["renders"][name] has "score", "segments" (per segment: score, parts,
    null_db, ...), "worst" scalars, "problems", "compare" (lmx.compare output, every measurement A vs B),
    "render_info", "seconds". details["groups"] is group_scores: {group: RMS of its render scores}
    for every group of GROUPS whose renders were all evaluated.
    """
    t0 = time.time()
    names = _names(renders)
    c = crop(segments)
    flat, extra = layered(overrides, files)
    tuning = nested_tuning(flat)
    tasks = [{"crop": _crop_dict(c), "name": n, "tuning": tuning, "settings": render_settings(n, extra),
              "gain_db": analysis_gain(n), "keep_result": bool(keep_result)} for n in names]
    raw = _evaluate_tasks(tasks, c, jobs, memo)
    score, per = _assemble(raw, names, weights, null_weight, render_weights)
    det = {"score": score, "renders": per, "segments": list(c.segments), "crop": c.key,
           "tuning_files": [os.path.abspath(p) for p in (files or [])], "overrides": dict(overrides or {}),
           "changed": changed(flat), "null_weight": null_weight, "weights": weights or {},
           "render_weights": render_weights or {}, "seconds": time.time() - t0}
    det["groups"] = group_scores(det)
    return score, det


def evaluate_wavs(wavs: dict, segments=None, weights: dict | None = None, null_weight: float = 1.0,
                  jobs: int = 2) -> tuple[float, dict]:
    """Score existing renders of the kit (or of crop(segments).kit_wav): {render name: wav path}."""
    names = _names(list(wavs))
    c = crop(segments)
    tasks = [{"crop": _crop_dict(c), "name": n, "wav": os.path.abspath(wavs[n]), "gain_db": analysis_gain(n)}
             for n in names]
    raw = _evaluate_tasks(tasks, c, jobs, memo=False)
    score, per = _assemble(raw, names, weights, null_weight, None)
    det = {"score": score, "renders": per, "segments": list(c.segments), "crop": c.key}
    det["groups"] = group_scores(det)
    return score, det


# ---------------------------------------------------------------------------------------------
# hold-out
# ---------------------------------------------------------------------------------------------

_HOLD_MEMO: dict = {}


def _holdout_ref() -> tuple[np.ndarray, np.ndarray, int]:
    """(dry, reference moved to the dry file's time, whole-sample lag found) for the hold-out pair."""
    if "ref" not in _HOLD_MEMO:
        dry, fs = io.load_wav(HOLDOUT_DRY)
        ref, _ = io.load_wav(HOLDOUT_REF, fs)
        n = min(len(dry), len(ref))
        lag = align.local_delay(dry, ref, fs, n - 2 * fs, -fs // 4, fs // 4)["lag"] if n > 3 * fs else 0
        _HOLD_MEMO["ref"] = (dry, align.apply_alignment(ref, lag, len(dry), 1, dry.shape[1]), int(lag), fs)
    return _HOLD_MEMO["ref"]


def null_windows(a: np.ndarray, b: np.ndarray, fs: int, window_s: float = 1.0, silence_db: float = -60.0) -> dict:
    """Null depth of a against b (dB, (a-b) relative to b) overall, per channel and in windows of window_s.

    Windows where b's RMS is below silence_db are skipped. Window stats: median, p90 (90th percentile,
    i.e. the bad end), max, min, n.
    """
    n = min(len(a), len(b))
    a, b = a[:n], b[:n]
    nd = cmp_mod.null_depth(a, b)
    w = int(round(window_s * fs))
    vals = []
    floor = float(dsp.lin(silence_db)) ** 2
    for i in range(0, n - w + 1, w):
        bb = b[i:i + w]
        eb = float(np.sum(bb * bb))
        if eb / bb.size < floor:
            continue
        dd = a[i:i + w] - bb
        vals.append(float(dsp.db10(max(float(np.sum(dd * dd)), 1e-300) / eb)))
    v = np.array(vals)
    win = {"window_s": window_s, "n": int(len(v))}
    if len(v):
        win.update({"median": float(np.median(v)), "p90": float(np.percentile(v, 90)),
                    "max": float(np.max(v)), "min": float(np.min(v)), "values": [round(x, 3) for x in vals]})
    return {"null_db": nd["null_db"], "null_db_per_channel": nd["null_db_per_channel"],
            "level_diff_db": nd["level_diff_db"], "windows": win}


def _levels(x: np.ndarray, fs: int) -> dict:
    return {"lufs": float(dsp.loudness_integrated(x, fs)), "true_peak_dbtp": float(dsp.db(dsp.true_peak(x, 4))),
            "peak_dbfs": float(dsp.db(dsp.peak(x)))}


def holdout(overrides: dict | None = None, files=None, window_s: float = 1.0, keep_audio: bool = False) -> dict:
    """Render the hold-out music through LufsMaxx (HOLDOUT_SETTINGS) and null it against the reference.

    Never fit against this. Returns {"null_db", "null_db_per_channel", "level_diff_db",
    "windows": {"median", "p90", ...}, "lmx": {"lufs", "true_peak_dbtp", "peak_dbfs"}, "ref": {...},
    "lag_samples", "subsample_vs_ref", "render_info", "seconds"}.
    """
    t0 = time.time()
    flat, extra = layered(overrides, files)
    settings = default_settings()
    settings.update(HOLDOUT_SETTINGS)
    settings.update(extra)
    dry, ref, lag, fs = _holdout_ref()
    y, info = _render_array(HOLDOUT_DRY, nested_tuning(flat), settings, fs)
    out = null_windows(y, ref, fs, window_s)
    n = min(len(y), len(ref))
    sub = align.subsample_delay(np.mean(ref[:n], axis=1), np.mean(y[:n], axis=1), fs)
    out.update({"lmx": _levels(y, fs), "ref": _levels(ref, fs), "lag_samples": lag, "subsample_vs_ref": sub,
                "render_info": info, "changed": changed(flat), "seconds": time.time() - t0})
    if keep_audio:
        out["audio"] = {"lmx": y, "ref": ref, "dry": dry}
    return out


# ---------------------------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------------------------

def _parse_sets(items) -> dict:
    out = {}
    for it in items or []:
        k, sep, v = it.partition("=")
        if not sep:
            raise ValueError(f"--set wants path=value, got '{it}'")
        try:
            out[k.strip()] = json.loads(v)
        except json.JSONDecodeError:
            out[k.strip()] = v
    return out


def _fmt(v, f="{:7.3f}") -> str:
    return "      -" if v is None else f.format(v)


def print_summary(score: float, det: dict, file=sys.stdout) -> None:
    """Render scores, then group scores (RMS of their renders), then the overall score."""
    print("render score (0 = identical)", file=file)
    for n, r in det["renders"].items():
        print(f"  {n:<14} {r['score']:7.3f}", file=file)
    groups = det.get("groups") or group_scores(det)
    if groups:
        print("group score (RMS of its renders)", file=file)
        for g, v in groups.items():
            print(f"  {g:<14} {v:7.3f}   {','.join(GROUPS[g]) if g != 'all' else '(all renders)'}", file=file)
    print(f"score {score:.6f}", file=file)


def print_details(score: float, det: dict, file=sys.stdout) -> None:
    names = list(det["renders"])
    segs = []
    for n in names:
        segs += [s for s in det["renders"][n]["segments"] if s not in segs]
    w = max([len(s) for s in segs] + [16])
    head = " " * w + "".join(f" {n[:9]:>9}" for n in names)
    print("segment score (0 = identical)", file=file)
    print(head, file=file)
    for s in segs:
        row = [det["renders"][n]["segments"].get(s, {}).get("score") for n in names]
        print(f"{s:<{w}}" + "".join(f" {_fmt(v, '{:9.3f}') if v is not None else '        -'}" for v in row),
              file=file)
    print(f"{'render score':<{w}}" + "".join(f" {det['renders'][n]['score']:9.3f}" for n in names), file=file)
    print("\nnull depth dB (A - B relative to B)", file=file)
    print(head, file=file)
    for s in segs:
        row = [det["renders"][n]["segments"].get(s, {}).get("null_db") for n in names]
        print(f"{s:<{w}}" + "".join(f" {v:9.1f}" if v is not None else "        -" for v in row), file=file)
    for n in names:
        for p in det["renders"][n]["problems"]:
            print(f"{n}: WARNING {p}", file=file)
    groups = det.get("groups") or group_scores(det)
    if groups:
        print("\ngroup score (RMS of its renders): " + ", ".join(f"{g} {v:.3f}" for g, v in groups.items()),
              file=file)
    print(f"\nseconds {det.get('seconds', 0):.1f}", file=file)
    print(f"score {score:.6f}", file=file)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("eval", "holdout"):
        p = sub.add_parser(name)
        p.add_argument("--tuning", nargs="+", default=[], metavar="JSON", help="tuning files, in order")
        p.add_argument("--set", action="append", default=[], metavar="PATH=VALUE", help="tunable override")
        p.add_argument("--out", default=None, help="write the details as JSON here")
        if name == "eval":
            p.add_argument("--renders", default="@all",
                           help="comma-separated names or @group (" + ", ".join("@" + g for g in GROUPS)
                           + "; default: @all, the 23 renders)")
            p.add_argument("--segments", nargs="+", default=None, help="segment names (comma or space separated)")
            p.add_argument("--weight", action="append", default=[], metavar="SEG=W", help="segment weight")
            p.add_argument("--null-weight", type=float, default=1.0)
            p.add_argument("--jobs", type=int, default=2)
            p.add_argument("--summary", action="store_true", help="print render and group scores only")
            p.add_argument("--full-json", action="store_true", help="--out includes every measurement")
    a = ap.parse_args(argv)
    sets = _parse_sets(a.set)
    if a.cmd == "eval":
        weights = {k: float(v) for k, v in (w.split("=", 1) for w in a.weight)}
        score, det = evaluate(sets, a.renders, a.segments, weights, a.null_weight, a.jobs, a.tuning)
        (print_summary if a.summary else print_details)(score, det)
        if a.out:
            if not a.full_json:
                for r in det["renders"].values():
                    r.pop("compare", None)
                    r.pop("result", None)
            io.save_json(a.out, det)
        return 0
    res = holdout(sets, a.tuning)
    w = res["windows"]
    print(f"hold-out null {res['null_db']:.2f} dB (L {res['null_db_per_channel'][0]:.2f}, "
          f"R {res['null_db_per_channel'][1]:.2f}); 1 s windows median {w.get('median', float('nan')):.2f}, "
          f"p90 {w.get('p90', float('nan')):.2f}, worst {w.get('max', float('nan')):.2f} (n={w['n']})")
    for side in ("lmx", "ref"):
        L = res[side]
        print(f"{side:>4}: {L['lufs']:.2f} LUFS, true peak {L['true_peak_dbtp']:+.2f} dBTP, "
              f"sample peak {L['peak_dbfs']:+.2f} dBFS")
    print(f"level A/B {res['level_diff_db']:+.3f} dB, lag {res['lag_samples']}, "
          f"sub-sample A vs B {res['subsample_vs_ref']:+.4f}, {res['seconds']:.1f} s")
    if a.out:
        io.save_json(a.out, res)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, RuntimeError) as e:
        print(f"harness.py: {e}", file=sys.stderr)
        sys.exit(1)
