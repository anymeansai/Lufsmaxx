#!/usr/bin/env python3
"""Compare two renders of the LufsMaxx test signal: A (under test) against B (the target).

Usage:
  compare.py --manifest M.json --dry dry.wav --a name=path --b name=path
             [--out DIR] [--ceiling-db -0.1] [--ceiling-a-db X] [--ceiling-b-db X]
             [--only seg,seg] [--weight seg=W ...] [--no-plots]

Both renders are aligned to the dry file and analysed like analyze.py does.
Per segment the report gives the null depth (level of A - B relative to B, in
dB), the difference of the gain traces (RMS and largest, in dB) and the
difference of every single measurement. One overall score sums it all up;
lmx/compare.py says how it is formed. 0 means identical. A fitter minimises it.

Writes DIR/<A>-vs-<B>.json and DIR/<A>-vs-<B>-*.png (the plots of analyze.py
with both renders overlaid), prints a table and ends with a line "score X".

A path may also be a .json written by analyze.py. That render is then not
analysed again, and null depths are left out because there is no audio.

Exit status: 0 fine, 2 when a render has a problem (see the WARNING lines), 1 on errors.
"""
from __future__ import annotations

import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from lmx import analysis, io, report  # noqa: E402
from lmx import compare as cmp_mod  # noqa: E402

KIT = os.path.join(HERE, "..", "measurement-kit")


def load_side(arg: str, dry, manifest, ceiling_db: float, gain_db: float, only):
    """One side of the comparison: (name, result, aligned audio or None)."""
    name, path = io.split_named(arg)
    if path.lower().endswith(".json"):
        with open(path) as f:
            result = json.load(f)
        if "segments" not in result:
            raise ValueError(f"{path} is not an analysis written by analyze.py")
        return name, result, None
    y, _ = io.load_wav(path, manifest.fs)
    result, aligned = analysis.analyze(dry, y, manifest, ceiling_db, gain_db, only)
    result["name"], result["file"] = name, os.path.abspath(path)
    return name, io.to_jsonable(result), aligned


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--manifest", default=os.path.join(KIT, "LufsMaxx-test-48k.json"),
                    help="manifest written by make_test_signal.py")
    ap.add_argument("--dry", default=os.path.join(KIT, "LufsMaxx-test-48k.wav"), help="the test signal itself")
    ap.add_argument("--a", required=True, metavar="NAME=PATH", help="the render under test (WAV, or JSON from analyze.py)")
    ap.add_argument("--b", required=True, metavar="NAME=PATH", help="the render to match (WAV, or JSON from analyze.py)")
    ap.add_argument("--ceiling-db", type=float, default=-0.1, help="output ceiling of both renders in dBFS (default -0.1)")
    ap.add_argument("--ceiling-a-db", type=float, default=None, help="ceiling of A, if it differs")
    ap.add_argument("--ceiling-b-db", type=float, default=None, help="ceiling of B, if it differs")
    ap.add_argument("--gain-db", type=float, default=0.0, help="input gain of both limiters in dB (default 0)")
    ap.add_argument("--out", default="comparison", help="directory for the JSON and PNG files (default ./comparison)")
    ap.add_argument("--only", default=None, help="comma-separated segment names to compare (default: all)")
    ap.add_argument("--weight", action="append", default=[], metavar="SEGMENT=W",
                    help="weight of one segment in the score (default 1; repeat for more)")
    ap.add_argument("--no-plots", action="store_true", help="write the JSON only")
    args = ap.parse_args(argv)

    manifest = io.load_manifest(args.manifest)
    dry, _fs = io.load_wav(args.dry, manifest.fs)
    only = [s.strip() for s in args.only.split(",")] if args.only else None
    weights = {}
    for w in args.weight:
        seg, _, val = w.partition("=")
        manifest.segment(seg.strip())
        weights[seg.strip()] = float(val)
    for name in only or []:
        manifest.segment(name)

    ca = args.ceiling_db if args.ceiling_a_db is None else args.ceiling_a_db
    cb = args.ceiling_db if args.ceiling_b_db is None else args.ceiling_b_db
    name_a, res_a, al_a = load_side(args.a, dry, manifest, ca, args.gain_db, only)
    name_b, res_b, al_b = load_side(args.b, dry, manifest, cb, args.gain_db, only)

    out = cmp_mod.compare(res_a, res_b, manifest, al_a, al_b, weights=weights, only=only)
    out["a"] = {"name": name_a, "file": res_a.get("file"), "ceiling_db": res_a.get("ceiling_db"),
                "alignment": res_a.get("alignment"), "problems": res_a.get("problems", [])}
    out["b"] = {"name": name_b, "file": res_b.get("file"), "ceiling_db": res_b.get("ceiling_db"),
                "alignment": res_b.get("alignment"), "problems": res_b.get("problems", [])}

    os.makedirs(args.out, exist_ok=True)
    prefix = f"{io.safe_name(name_a)}-vs-{io.safe_name(name_b)}"
    json_path = os.path.join(args.out, prefix + ".json")
    io.save_json(json_path, out)
    for name, res in ((name_a, res_a), (name_b, res_b)):
        if res.get("alignment"):
            print(f"{name}: {report.alignment_line(res['alignment'])}")
        for p in res.get("problems", []):
            print(f"{name}: WARNING {p}")
    print(report.comparison(name_a, name_b, out))
    n_plots = 0
    if not args.no_plots:
        from lmx import plots
        n_plots = len(plots.plot_all([(name_a, res_a), (name_b, res_b)], args.out, prefix))
    print(f"  wrote {json_path} and {n_plots} plots in {args.out}")
    print(f"score {out['score']:.6f}")
    return 2 if (res_a.get("problems") or res_b.get("problems")) else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, RuntimeError) as e:
        print(f"compare.py: {e}", file=sys.stderr)
        sys.exit(1)
