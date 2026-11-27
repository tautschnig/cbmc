#!/usr/bin/env python3
"""Evaluate goto-instrument --show-loop-bounds (the difference-constraint
bound analysis of src/bound-analysis/loop_bounds.h).

Three modes:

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

  cbmc-check
           Tests the soundness of the bounds with CBMC on C files. For every
           function with loops, and every combination of small values of
           its parameters (--values; 1 and 3 only for functions with more
           than 4 parameters), it evaluates the bound of each loop, calls
           the function with these values from a harness and runs CBMC with
           --unwindset L:bound+1 for each bounded loop L and
           --unwinding-assertions. CBMC explores all non-deterministic
           choices, so a failing unwinding assertion of a bounded loop is a
           run with more iterations than the bound (a violation). A
           valuation is skipped if no loop has a bound, or if a bound
           exceeds --max-unwind or cannot be evaluated (e.g. it depends on
           a global variable). Loops without a bound get unwinding limit 6
           and are not checked. CBMC counts iterations per entry of a loop,
           while the bounds count them over a whole call, so for inner
           loops the check is weaker than the bound. --sabotage uses
           L:bound instead, which must report violations wherever a bound
           is reached. The exit status is 1 if there is a violation.
           Example:

             loop_bounds_eval.py --goto-cc build/bin/goto-cc \\
               --goto-instrument build/bin/goto-instrument \\
               cbmc-check --cbmc build/bin/cbmc \\
               regression/goto-instrument-loop-bounds/*/main.c

Each run of goto-instrument and of CBMC is limited in memory (ulimit -v)
and time. Results are written as JSON (--json) and summarised on standard
output.
"""

import argparse
import ast
import collections
import fractions
import glob
import itertools
import json
import math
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


def evaluate_bound(text, env):
    """The value of a bound expression as printed by --show-loop-bounds
    (+, -, *, /, ^, max, min, floor over integers and variables) for the
    values env of its variables. Raises ValueError for anything else,
    including variables without a value."""
    def value(node):
        if isinstance(node, ast.Expression):
            return value(node.body)
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return fractions.Fraction(node.value)
        if isinstance(node, ast.Name):
            if node.id not in env:
                raise ValueError("no value for %s" % node.id)
            return fractions.Fraction(env[node.id])
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub):
            return -value(node.operand)
        if isinstance(node, ast.BinOp):
            left, right = value(node.left), value(node.right)
            if isinstance(node.op, ast.Add):
                return left + right
            if isinstance(node.op, ast.Sub):
                return left - right
            if isinstance(node.op, ast.Mult):
                return left * right
            if isinstance(node.op, ast.Div) and right != 0:
                return left / right
            if (isinstance(node.op, ast.Pow) and right.denominator == 1
                    and 0 <= right <= 64):
                return left ** int(right)
        if (isinstance(node, ast.Call) and isinstance(node.func, ast.Name)
                and node.args and not node.keywords):
            operands = [value(a) for a in node.args]
            if node.func.id == "max":
                return max(operands)
            if node.func.id == "min":
                return min(operands)
            if node.func.id == "floor" and len(operands) == 1:
                return fractions.Fraction(math.floor(operands[0]))
        raise ValueError("cannot evaluate %s" % ast.dump(node))

    try:
        tree = ast.parse(text.replace("^", "**"), mode="eval")
    except SyntaxError as e:
        raise ValueError(str(e))
    result = value(tree)
    if result.denominator != 1:
        raise ValueError("%s is not an integer" % result)
    return int(result)


def run_bounded(command, timeout, memory_kib):
    """Runs command (a list) with ulimit -v memory_kib and timeout; returns
    (exit status, standard output and error)."""
    p = subprocess.run(
        ["bash", "-c", 'ulimit -v %d; exec timeout %d "$@"' %
         (memory_kib, timeout), "bash"] + command,
        capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def parameters_of(source, function):
    """The parameter names of the definition of function in the C source
    text, or None if no definition is found."""
    m = re.search(r"\b%s\s*\(([^)]*)\)\s*\{" % re.escape(function), source)
    if not m:
        return None
    params = [p.strip() for p in m.group(1).split(",")]
    params = [p for p in params if p and p != "void"]
    return [re.split(r"[\s*]+", p)[-1] for p in params]


def cbmc_check(args):
    values = [int(v) for v in args.values.split(",")]
    os.makedirs(args.work_dir, exist_ok=True)
    summary = collections.Counter(
        {"checked": 0, "violated": 0, "skipped": 0, "errors": 0})
    records = []
    for index, path in enumerate(args.inputs):
        name = "%d_%s" % (index, re.sub(r"\W", "_", os.path.splitext(
            os.path.relpath(path))[0]))
        gb = os.path.join(args.work_dir, name + ".gb")
        p = subprocess.run([args.goto_cc, path, "-o", gb],
                           capture_output=True, text=True)
        if p.returncode != 0:
            summary["errors"] += 1
            print("ERROR %s: goto-cc failed: %s" % (path, p.stderr[-300:]))
            continue
        functions, status, _ = run_goto_instrument(
            args, gb, ["--loop-bounds-no-per-entry"] + args.options.split(),
            args.timeout, args.memory)
        if status != 0:
            summary["errors"] += 1
            print("ERROR %s: goto-instrument status %s" % (path, status))
            continue
        source = open(path).read()
        for fn in functions:
            loops = fn.get("loops", [])
            if not loops:
                continue
            pnames = parameters_of(source, fn["function"])
            if pnames is None:
                summary["functions without definition found"] += 1
                continue
            domain = [1, 3] if len(pnames) > 4 else values
            for combination in itertools.product(domain,
                                                 repeat=len(pnames)):
                env = dict(zip(pnames, combination))
                record = {"file": path, "function": fn["function"],
                          "values": env}
                records.append(record)
                unwindset, checked = [], []
                for loop in loops:
                    if not loop["bounded"]:
                        unwindset += ["%s:6" % i for i in loop["loopIds"]]
                        continue
                    try:
                        bound = evaluate_bound(loop["bound"], env)
                    except ValueError as e:
                        record["skipped"] = "%s: %s" % (loop["bound"], e)
                        break
                    if bound > args.max_unwind:
                        record["skipped"] = "bound %d of %s" % (
                            bound, ",".join(loop["loopIds"]))
                        break
                    limit = bound if args.sabotage else bound + 1
                    unwindset += ["%s:%d" % (i, limit)
                                  for i in loop["loopIds"]]
                    checked += loop["loopIds"]
                if not checked and "skipped" not in record:
                    record["skipped"] = "no bounded loop"
                if "skipped" in record:
                    summary["skipped"] += 1
                    continue
                harness = os.path.join(args.work_dir, name + "_harness.c")
                with open(harness, "w") as out:
                    out.write(source)
                    out.write("\nvoid __lb_harness(void) { %s(%s); }\n" % (
                        fn["function"],
                        ", ".join(str(v) for v in combination)))
                record["unwindset"] = unwindset
                _, out = run_bounded(
                    [args.cbmc, harness, "--function", "__lb_harness",
                     "--unwindset", ",".join(unwindset),
                     "--unwinding-assertions", "--no-standard-checks",
                     "--no-built-in-assertions"],
                    args.timeout, args.memory)
                summary["checked"] += 1
                properties = ["[%s.unwind.%s]" % tuple(i.rsplit(".", 1))
                              for i in checked]
                failures = [line for line in out.splitlines()
                            if "FAILURE" in line and
                            any(p in line for p in properties)]
                if failures:
                    summary["violated"] += 1
                    record["violations"] = failures
                    print("VIOLATION %s %s %s %s" % (
                        path, fn["function"], env, failures[:3]))
                elif "VERIFICATION" not in out:
                    summary["errors"] += 1
                    record["error"] = out[-300:]
                    print("ERROR %s %s %s %s" % (
                        path, fn["function"], env, out[-300:]))
        print("%s done %s" % (path, dict(summary)), flush=True)
    print(dict(summary))
    if args.json:
        with open(args.json, "w") as out:
            json.dump(records, out, indent=1)
    return 1 if summary["violated"] else 0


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
    p = sub.add_parser("cbmc-check", help="check bounds with CBMC")
    p.add_argument("inputs", nargs="+", help="C files")
    p.add_argument("--cbmc", default="cbmc")
    p.add_argument("--values", default="0,1,2,3,4",
                   help="comma-separated parameter values")
    p.add_argument("--max-unwind", type=int, default=40,
                   help="skip valuations where a bound exceeds this")
    p.add_argument("--sabotage", action="store_true",
                   help="unwind each loop only bound times (must fail)")
    args = parser.parse_args()
    if args.mode == "sinn":
        sinn(args)
    elif args.mode == "objects":
        objects(args)
    else:
        return cbmc_check(args)


if __name__ == "__main__":
    sys.exit(main())
