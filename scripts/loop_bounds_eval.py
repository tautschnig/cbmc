#!/usr/bin/env python3
"""Evaluate goto-instrument --show-loop-bounds (the difference-constraint
bound analysis of src/bound-analysis/loop_bounds.h).

Two modes:

  sinn     Runs the analysis on the "challenging iteration patterns" of
           Sinn, Zuleger and Veith (TPDB Complexity_C_Integer/Sinn_2016)
           and compares the asymptotic class of each function's cost with
           the expected class and the result of loopus'15 (JAR 2017,
           Table 12). Optionally adds the classes KoAT2 found on the same
           ITSs (JSON lines of scripts/its_external.py).

  objects  Runs the analysis on goto binaries (e.g. object files built with
           goto-cc) and aggregates, per function and per loop, whether a
           bound was found, its class, the failure reasons, the precision
           losses of the ITS translation and the run time.

Each run of goto-instrument is limited in memory (ulimit -v) and time.
Results are written as JSON (--json) and summarised on standard output.
"""

import argparse
import collections
import glob
import json
import os
import re
import subprocess
import sys
import time

# JAR 2017 Table 12 (thesis Table 5.5): expected complexity and the result
# of loopus'15 ("tight" or the class it reported)
TABLE12 = {
    "cf_decode_eol": ("O(n)", "tight"),
    "cryptRandWriteFile": ("O(n)", "tight"),
    "encode_mcu_AC_refine": ("O(n)", "tight"),
    "hc_compute": ("O(n^2)", "tight"),
    "inflated_stored": ("O(n)", "tight"),
    "PackBitsEncode": ("O(n)", "tight"),
    "s_SFD_process": ("O(n)", "tight"),
    "send_tree": ("O(n)", "tight"),
    "sendMTFValues": ("O(n)", "tight"),
    "set_color_ht": ("O(n^2)", "tight"),
    "subsetdump": ("O(n)", "tight"),
    "zwritehexstring_at": ("O(n)", "tight"),
    "analyse_other": ("O(n^3)", "O(n^4)"),
    "ApplyBndRobin": ("O(n^4)", "tight"),
    "asctoeg": ("O(n^2)", "tight"),
    "Configure": ("O(n)", "O(n^2)"),
    "load_mems": ("O(n)", "tight"),
    "local_alloc": ("O(n)", "tight"),
    "ParseFile": ("O(n)", "tight"),
    "Perl_scan_vstring": ("O(n)", "tight"),
    "SingleLinkCluster": ("O(n^2)", "tight"),
    "xdr3dfcoord": ("O(n)", "tight"),
    "XNU": ("O(n)", "tight"),
}


def degree(text):
    """Degree of a class such as 'O(n^2)': 0, 1, 2, ...; 'inf' for
    unbounded; None if unknown."""
    if text is None:
        return None
    t = text.replace(" ", "")
    if t in ("unbounded", "Infinity", "O(inf)"):
        return "inf"
    m = re.fullmatch(r"O\((.*)\)", t)
    inner = m.group(1) if m else t
    if inner == "1":
        return 0
    if inner == "n":
        return 1
    m = re.fullmatch(r"n\^(\d+)", inner)
    if m:
        return int(m.group(1))
    return None


def run_goto_instrument(args, goto_binary, options, timeout, memory_kib):
    """Runs goto-instrument --show-loop-bounds --json-ui on goto_binary and
    returns (list of function results, exit status, seconds)."""
    command = " ".join(
        [args.goto_instrument, goto_binary, "--show-loop-bounds", "--json-ui"]
        + options)
    start = time.time()
    try:
        p = subprocess.run(
            ["bash", "-c", "ulimit -v %d; exec timeout %d %s" %
             (memory_kib, timeout, command)],
            capture_output=True, text=True, timeout=timeout + 60)
        status = p.returncode
        out = p.stdout
    except subprocess.TimeoutExpired:
        status, out = "timeout", ""
    seconds = time.time() - start
    functions = []
    try:
        for entry in json.loads(out):
            if "loopBounds" in entry:
                functions.extend(entry["loopBounds"])
    except ValueError:
        pass
    if status == 124:
        status = "timeout"
    return functions, status, seconds


def sinn(args):
    files = sorted(glob.glob(os.path.join(args.tpdb_root, "Sinn_2016", "*.c")))
    koat2 = {}
    for path in args.koat2_jsonl or []:
        for line in open(path):
            d = json.loads(line)
            koat2[os.path.basename(d["file"])] = d.get("koat2")
    os.makedirs(args.work_dir, exist_ok=True)
    results = []
    for f in files:
        name = os.path.basename(f)
        stem = re.sub(r"^(cBench|CPU2006)_", "", name[:-2])
        expected, loopus = TABLE12.get(stem, (None, None))
        if expected is None:
            m = re.search(r"Complexity: *(O\([^)]*\))", open(f).read())
            expected = m.group(1) if m else None
        gb = os.path.join(args.work_dir, name[:-2] + ".gb")
        subprocess.run([args.goto_cc, f, "-o", gb], check=True,
                       capture_output=True)
        functions, status, seconds = run_goto_instrument(
            args, gb, args.options.split(), args.timeout, args.memory)
        # the function with loops (each file has one)
        with_loops = [fn for fn in functions if fn.get("loops")]
        fn = max(with_loops, key=lambda x: len(x["loops"])) \
            if with_loops else None
        ours = fn["cost"]["class"] if fn else None
        d_exp, d_ours = degree(expected), degree(ours)
        if d_ours == "inf" or d_ours is None:
            verdict = "unbounded"
        elif d_exp is None:
            verdict = "bounded"
        elif d_ours == d_exp:
            verdict = "tight"
        elif d_ours > d_exp:
            verdict = "not tight"
        else:
            verdict = "BELOW EXPECTED"
        r = {"file": name, "function": fn["function"] if fn else None,
             "expected": expected, "loopus15": loopus, "ours": ours,
             "bound": fn["cost"]["bound"] if fn else None,
             "verdict": verdict, "koat2": koat2.get(name),
             "seconds": round(seconds, 2), "status": status}
        results.append(r)
        print("%-34s %-8s %-9s %-11s %-10s %-9s %6.2fs" % (
            name[:-2], expected or "-", (loopus or "-")[:9], ours or "-",
            verdict, r["koat2"] or "-", seconds), flush=True)
    counts = collections.Counter(
        r["verdict"] for r in results if r["loopus15"] is not None)
    print("Table 12 benchmarks: %s" % dict(counts))
    loopus_tight = sum(1 for r in results if r["loopus15"] == "tight")
    print("loopus'15 tight: %d of %d" % (
        loopus_tight, sum(1 for r in results if r["loopus15"])))
    if args.json:
        with open(args.json, "w") as out:
            json.dump(results, out, indent=1)


def objects(args):
    inputs = list(args.inputs)
    if args.list:
        base = os.path.dirname(args.list) if args.base is None else args.base
        for line in open(args.list):
            line = line.strip()
            if line:
                inputs.append(os.path.join(base, line))
    records = []
    for obj in inputs:
        functions, status, seconds = run_goto_instrument(
            args, obj, args.options.split(), args.timeout, args.memory)
        records.append({"object": obj, "status": status,
                        "seconds": round(seconds, 2), "functions": functions})
        nloops = sum(len(f.get("loops", [])) for f in functions)
        print("%-70s %s %6.1fs functions %d loops %d" % (
            obj[-70:], status, seconds, len(functions), nloops), flush=True)
    if args.json:
        with open(args.json, "w") as out:
            json.dump(records, out)
    summarise(records)


def summarise(records):
    functions = [f for r in records for f in r["functions"]]
    analysed = [f for f in functions if f.get("analysed")]
    with_loops = [f for f in analysed if f.get("loops")]
    loops = [l for f in with_loops for l in f["loops"]]
    bounded = [l for l in loops if l["bounded"]]
    per_entry = [l for l in loops if l.get("perEntry", {}).get("bounded")]
    cost_bounded = [f for f in with_loops if f["cost"]["bounded"]]
    print("objects: %d (status: %s)" % (
        len(records),
        dict(collections.Counter(str(r["status"]) for r in records))))
    print("functions: %d, analysed %d, with loops %d, cost bounded %d" % (
        len(functions), len(analysed), len(with_loops), len(cost_bounded)))
    print("loops: %d, bounded %d, bounded per entry %d, exact ITS %d" % (
        len(loops), len(bounded), len(per_entry),
        sum(1 for l in loops if l.get("exact"))))
    print("loop classes: %s" % dict(collections.Counter(
        l["class"] for l in loops)))
    print("per-entry classes: %s" % dict(collections.Counter(
        l.get("perEntry", {}).get("class", "-") for l in loops)))
    print("function cost classes: %s" % dict(collections.Counter(
        f["cost"]["class"] for f in with_loops)))
    reasons = collections.Counter()
    for l in loops:
        if not l["bounded"]:
            reasons[l.get("reason", "?").split(":")[0]] += 1
    print("reasons for unbounded loops: %s" % dict(reasons))
    losses = collections.Counter()
    for l in loops:
        if not l["bounded"]:
            for k in l.get("precisionLosses", {}):
                losses[k] += 1
    print("precision losses of unbounded loops: %s" % dict(losses))
    errors = collections.Counter(
        f.get("error", "").split(":")[0] for f in functions
        if not f.get("analysed"))
    print("functions not analysed: %s" % dict(errors))
    times = sorted(float(f["statistics"]["seconds"]) for f in with_loops)
    if times:
        def q(p):
            return times[min(len(times) - 1, int(p * len(times)))]
        print("seconds per function with loops: median %.3f, 90%% %.3f, "
              "max %.3f, total %.1f" % (q(0.5), q(0.9), times[-1],
                                        sum(times)))


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("--goto-cc", default="goto-cc")
    parser.add_argument("--goto-instrument", default="goto-instrument")
    parser.add_argument("--options", default="",
                        help="further goto-instrument options")
    parser.add_argument("--timeout", type=int, default=300,
                        help="seconds per goto-instrument run")
    parser.add_argument("--memory", type=int, default=33554432,
                        help="address-space limit in KiB (ulimit -v)")
    parser.add_argument("--json", help="write the results as JSON")
    parser.add_argument("--work-dir", default="loop-bounds-work")
    sub = parser.add_subparsers(dest="mode", required=True)
    p = sub.add_parser("sinn", help="the Sinn_2016 benchmarks")
    p.add_argument("--tpdb-root", required=True,
                   help="the Complexity_C_Integer directory of TPDB")
    p.add_argument("--koat2-jsonl", action="append",
                   help="results of scripts/its_external.py")
    p = sub.add_parser("objects", help="goto binaries")
    p.add_argument("inputs", nargs="*")
    p.add_argument("--list", help="file with one goto binary per line")
    p.add_argument("--base", help="directory the --list paths are relative "
                   "to (default: that of the list)")
    args = parser.parse_args()
    if args.mode == "sinn":
        sinn(args)
    else:
        objects(args)


if __name__ == "__main__":
    sys.exit(main())
