#!/usr/bin/env python3
"""Merge the fitted tuning layers and bake them into the engine as C++.

    python3 measure/fit/bake.py            # merge, then cpp
    python3 measure/fit/bake.py merge      # fitted-<n>-*.json -> fitted-tuning.json
    python3 measure/fit/bake.py cpp        # fitted-tuning.json -> dsp/src/FittedTuning.cpp
    python3 measure/fit/bake.py check      # the renderer's --print-tuning equals fitted-tuning.json

merge: starts from struct-defaults.json (the Tuning struct defaults, as --print-tuning printed them
before the fit was baked in) and applies every measure/fit/fitted-<n>-<name>.json in the order of n.
A layer holds dotted paths ("multiband.selector.capBase.1": 0.45) or nested JSON; keys starting
with "_" are notes. The result goes through the renderer's --print-tuning, so fitted-tuning.json
is a complete tuning in the renderer's own format, every value already rounded to its field type.

cpp: writes dsp/src/FittedTuning.cpp, the body of lufsmaxx::fittedTuning(). Every value is set
the way the renderer reads it from JSON (a double converted to the field type), so a render with
no --tuning equals a render with --tuning fitted-tuning.json bit for bit. Values that differ from
the struct defaults are marked with the layer that set them.

After a re-fit: run this script, rebuild (cmake --build build-engine), then run `check`.
If a Tuning struct default changes, regenerate struct-defaults.json from a build in which
fittedTuning() returns Tuning{} (or edit it by hand).
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
RENDERER = os.environ.get("LMX_RENDERER", os.path.join(ROOT, "build-engine", "tools", "lufsmaxx-render"))
DEFAULTS = os.path.join(HERE, "struct-defaults.json")
FITTED = os.path.join(HERE, "fitted-tuning.json")
CPP = os.path.join(ROOT, "dsp", "src", "FittedTuning.cpp")

# JSON path -> C++ member path, where visit() names a member differently.
MEMBER_ALIASES = {
    "catchLimiter.holdSec": "catchLimiter.shape.holdSec",
    "catchLimiter.releaseFastSec": "catchLimiter.shape.releaseFastSec",
    "catchLimiter.releaseSlowSec": "catchLimiter.shape.releaseSlowSec",
}


def flatten(obj, prefix: str = "") -> dict:
    """Nested JSON (or dotted keys, or a mix) -> {"a.b.0": value}, in document order; top-level "_" keys dropped."""
    out = {}

    def walk(v, p):
        if isinstance(v, dict):
            for k, w in v.items():
                if not p and str(k).startswith("_"):
                    continue
                walk(w, f"{p}.{k}" if p else str(k))
        elif isinstance(v, list):
            for i, w in enumerate(v):
                walk(w, f"{p}.{i}")
        else:
            out[p] = v

    walk(obj, prefix)
    return out


def nest(flat: dict, template) -> dict:
    """Write the values of `flat` into a copy of the nested `template`."""
    t = json.loads(json.dumps(template))
    for path, v in flat.items():
        parts = path.split(".")
        node = t
        for p in parts[:-1]:
            node = node[int(p)] if isinstance(node, list) else node[p]
        if isinstance(node, list):
            node[int(parts[-1])] = v
        else:
            node[parts[-1]] = v
    return t


def layer_files() -> list[str]:
    """measure/fit/fitted-<n>-<name>.json, in the order of n."""
    files = glob.glob(os.path.join(HERE, "fitted-*-*.json"))
    numbered = [(int(m.group(1)), f) for f in files if (m := re.match(r"fitted-(\d+)-", os.path.basename(f)))]
    return [f for _, f in sorted(numbered)]


def load(path: str):
    with open(path) as f:
        return json.load(f)


def sources() -> dict:
    """{dotted path: layer name} for every path a layer sets (the last layer wins)."""
    out = {}
    for f in layer_files():
        for k in flatten(load(f)):
            out[k] = os.path.basename(f)[: -len(".json")]
    return out


def renderer_tuning(tuning_file: str | None = None) -> str:
    cmd = [RENDERER, "--print-tuning"] + (["--tuning", tuning_file] if tuning_file else [])
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode:
        raise RuntimeError(f"{' '.join(cmd)} failed: {p.stderr.strip()}")
    return p.stdout


def merge(out_path: str = FITTED, verbose: bool = True) -> dict:
    base = load(DEFAULTS)
    flat = flatten(base)
    for f in layer_files():
        layer = flatten(load(f))
        unknown = [k for k in layer if k not in flat]
        if unknown:
            raise KeyError(f"{os.path.basename(f)}: unknown tunable(s) {unknown}")
        flat.update(layer)
        if verbose:
            print(f"layer {os.path.basename(f)}: {len(layer)} value(s)")
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as tmp:
        json.dump(nest(flat, base), tmp)
    try:
        text = renderer_tuning(tmp.name)
    finally:
        os.unlink(tmp.name)
    with open(out_path, "w") as f:
        f.write(text)
    merged = flatten(json.loads(text))
    if verbose:
        n = sum(1 for k, v in merged.items() if flatten(base)[k] != v)
        print(f"wrote {os.path.relpath(out_path, ROOT)}: {len(merged)} values, {n} differ from the struct defaults")
    return merged


def cpp_member(path: str) -> str:
    path = MEMBER_ALIASES.get(path, path)
    out = []
    for p in path.split("."):
        if p.isdigit():
            out[-1] += f"[{p}]"
        else:
            out.append(p)
    return "t." + ".".join(out)


def literal(v) -> str:
    """A C++ double literal that reads as the same double as the JSON text does."""
    if isinstance(v, bool):
        return "1.0" if v else "0.0"
    if isinstance(v, int):
        return f"{v}.0"
    text = repr(float(v))          # shortest text that reads back as the same double
    if "e" not in text and "." not in text and "inf" not in text and "nan" not in text:
        text += ".0"
    return text


CPP_HEAD = """\
// Generated by measure/fit/bake.py from measure/fit/fitted-tuning.json. Do not edit by hand:
// change the fit layers (measure/fit/fitted-<n>-*.json), then run  python3 measure/fit/bake.py
// Values marked "fitted" differ from the Tuning struct defaults; the comment names the layer that
// set them and the struct default. Every other value is the struct default, repeated so that this
// tuning stays exactly fitted-tuning.json even if a struct default changes later.

#include "lufsmaxx/Tuning.h"

namespace lufsmaxx {
namespace {

/** Sets a field the way the offline tools read it from JSON: a double, converted to the field type. */
template <class T> void put (T& field, double value) noexcept { field = static_cast<T> (value); }

Tuning makeFittedTuning() noexcept
{
    Tuning t;
"""

CPP_TAIL = """\
    return t;
}

} // namespace

const Tuning& fittedTuning() noexcept
{
    static const Tuning fitted = makeFittedTuning();
    return fitted;
}

} // namespace lufsmaxx
"""


def cpp(in_path: str = FITTED, out_path: str = CPP, verbose: bool = True) -> None:
    fitted = flatten(load(in_path))
    defaults = flatten(load(DEFAULTS))
    src = sources()
    lines, group, nfit = [], None, 0
    for path, v in fitted.items():
        top = path.split(".")[0] if path.count(".") else "(top level)"
        sub = ".".join(path.split(".")[:2]) if path.startswith("multiband.") else top
        if sub != group:
            lines.append(f"\n    // {sub}")
            group = sub
        line = f"    put ({cpp_member(path)}, {literal(v)});"
        if defaults.get(path) != v:
            nfit += 1
            line += f"  // fitted ({src.get(path, '?')}), default {defaults.get(path)}"
        lines.append(line)
    text = CPP_HEAD + "\n".join(lines).lstrip("\n").replace("\n\n    //", "\n\n    //") + "\n\n" + CPP_TAIL
    text = text.replace("    Tuning t;\n    //", "    Tuning t;\n\n    //", 1)
    with open(out_path, "w") as f:
        f.write(text)
    if verbose:
        print(f"wrote {os.path.relpath(out_path, ROOT)}: {len(fitted)} values, {nfit} fitted")


def check(in_path: str = FITTED) -> bool:
    printed = renderer_tuning()
    with open(in_path) as f:
        same = f.read() == printed
    print("--print-tuning equals fitted-tuning.json" if same else "--print-tuning DIFFERS from fitted-tuning.json")
    return same


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("step", nargs="?", choices=("all", "merge", "cpp", "check"), default="all")
    a = ap.parse_args(argv)
    if a.step in ("all", "merge"):
        merge()
    if a.step in ("all", "cpp"):
        cpp()
    if a.step == "check":
        return 0 if check() else 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, KeyError, RuntimeError, ValueError) as e:
        print(f"bake.py: {e}", file=sys.stderr)
        sys.exit(1)
