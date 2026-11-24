#!/usr/bin/env python3
"""Run external complexity analysers on integer transition systems (ITSs)
exported by goto-instrument.

For each C file (or goto binary), the script
1. compiles it with goto-cc (C files only),
2. exports the ITS of one function with goto-instrument --export-its-ari and
   --export-its-koat, and records the translation summary of --show-its,
3. runs KoAT2 (upper bounds, KoAT format) and LoAT (lower bounds, ARI
   format) with a time limit, and parses their results,
4. optionally compares with the per-benchmark termCOMP results (the HTML
   pages of https://termcomp.github.io/, e.g. Y2026-Complexity__C.html).

KoAT2 and LoAT are not part of CBMC; they are run as separate processes
(LoAT is GPL-licensed). The tool commands are given as command prefixes, in
which {timeout} and {dir} (the work directory) are substituted, so that the
tools can run in a container, e.g.:

  --koat2 'docker run --rm --memory=32g -v {dir}:{dir} -v /opt/its:/t:ro img
           timeout {timeout} qemu-x86_64 /t/koat2_static'

The tools are not vendored. KoAT2 publishes a static x86-64 binary
(koat2_static.zst) at github.com/aprove-developers/KoAT2-Releases/releases,
LoAT one (loat-static) at github.com/LoAT-developers/LoAT/releases. On an
aarch64 host, both run under qemu-user, e.g. in a Debian container with the
qemu-user package installed (an image built from "FROM debian:bookworm" and
"RUN apt-get install -y qemu-user").

LoAT may print its result and continue to search for a better one until it
is stopped; a result printed before the time limit is used. A lower bound
of LoAT above the upper bound of KoAT2 is reported as a conflict.

Results are printed as a table and written as JSON lines with --json.
"""

import argparse
import html
import json
import os
import re
import shlex
import subprocess
import sys
import time

DEGREE_RE = re.compile(r"n\^(\d+)")


def degree_of_class(text):
    """Map a complexity class string such as 'O(n^2)', 'Omega(n^1)',
    'Infinity' or 'NON_POLY' to a degree: 0 for constant, k for n^k, 0.5
    for logarithmic, 'exp' for exponential, 'inf' for unbounded, 'finite'
    for an unknown finite bound, None if unknown."""
    if text is None:
        return None
    t = text.replace(" ", "")
    m = re.match(r"^(?:Omega|O|Theta)\((.*)\)$", t)
    inner = m.group(1) if m else t
    if inner in ("?", "MAYBE", "", "timeout", "error"):
        return None
    if inner.lower() in ("omega", "inf", "infinity"):
        return "inf"
    if inner in ("NON_POLY", "EXP") or "^n" in inner or "2^" in inner:
        return "exp"
    if inner == "FINITE":
        return "finite"
    if inner == "1":
        return 0
    if inner == "n":
        return 1
    m = DEGREE_RE.fullmatch(inner)
    if m:
        return int(m.group(1))
    # products such as log(n)*n^2: polynomial degree plus 0.5 for logarithms
    factors = inner.split("*")
    degree = 0.0
    for f in factors:
        if re.fullmatch(r"log\(n\)(\^\d+)?", f):
            degree += 0.5
        elif f == "n":
            degree += 1
        elif DEGREE_RE.fullmatch(f):
            degree += int(DEGREE_RE.fullmatch(f).group(1))
        else:
            return None
    return degree


def degree_key(d):
    """Order on degrees for comparisons; None and 'finite' are not
    comparable."""
    if isinstance(d, (int, float)):
        return float(d)
    if d == "exp":
        return 1e9
    if d == "inf":
        return 1e10
    return None


def run(cmd, timeout, cwd=None):
    """Run cmd (a list), return (exit code, stdout, stderr, seconds)."""
    start = time.time()
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                           timeout=timeout)
        return p.returncode, p.stdout, p.stderr, time.time() - start
    except subprocess.TimeoutExpired as e:
        out = e.stdout.decode() if isinstance(e.stdout, bytes) else (
            e.stdout or "")
        return "timeout", out, "", time.time() - start


def expand(prefix, timeout, work_dir):
    return [a.replace("{timeout}", str(timeout)).replace("{dir}", work_dir)
            for a in shlex.split(prefix)]


def list_functions(goto_instrument, gb):
    """Functions with a body in the goto binary, excluding internal ones."""
    code, out, _, _ = run([goto_instrument, "--list-goto-functions", gb], 120)
    functions = []
    for line in out.splitlines():
        m = re.match(r"^(\S+) /\* (.*) \*/$", line)
        if m and "body not available" not in m.group(2):
            functions.append(m.group(1))
    return [f for f in functions if not f.startswith("__CPROVER")]


def choose_function(functions, stem):
    if len(functions) == 1:
        return functions[0]
    for candidate in ("main", stem):
        if candidate in functions:
            return candidate
    return functions[-1] if functions else None


def parse_summary(show_its):
    """Translation statistics from the Summary block of --show-its."""
    result = {}
    m = re.search(r"transitions: (\d+) \((\d+) exact\)", show_its)
    if m:
        result["transitions"] = int(m.group(1))
        result["exact_transitions"] = int(m.group(2))
    m = re.search(r"loops: (\d+) \((\d+) exact\)", show_its)
    if m:
        result["loops"] = int(m.group(1))
        result["exact_loops"] = int(m.group(2))
    m = re.search(
        r"locations: (\d+) \(loop headers: (\d+), auxiliary: (\d+)\)",
        show_its)
    if m:
        result["locations"] = int(m.group(1))
        result["auxiliary_locations"] = int(m.group(3))
    m = re.search(r"loops with exact control: (\d+)", show_its)
    if m:
        result["control_exact_loops"] = int(m.group(1))
    m = re.search(r"side conditions: (\d+)", show_its)
    if m:
        result["side_conditions"] = int(m.group(1))
    m = re.search(r"\n  assumptions: (\d+)", show_its)
    if m:
        result["assumptions"] = int(m.group(1))
    result["reasons"] = {
        k: int(v) for k, v in re.findall(r"reason ([a-z -]+): (\d+)",
                                         show_its)}
    return result


def koat_arguments(koat_file):
    """Names of the arguments of the start location of a KoAT file."""
    with open(koat_file) as f:
        for line in f:
            m = re.match(r"\s*\w+\(([^)]*)\)\s*-", line)
            if m:
                return [a.strip() for a in m.group(1).split(",") if a.strip()]
    return []


def parse_koat(out, arguments):
    """KoAT2 'analyse -r overall' prints e.g. '3 + 5*Arg_0 {O(n)}'."""
    for line in out.splitlines():
        m = re.match(r"^(.*)\{(.*)\}\s*$", line.strip())
        if m:
            expr = m.group(1).strip()
            for i, name in sorted(enumerate(arguments), reverse=True):
                expr = expr.replace("Arg_%d" % i, name)
            return m.group(2).strip(), expr
    return None, None


def parse_loat(out):
    m = re.search(r"WORST_CASE\(([^,]*),([^)]*(?:\))?)\)", out)
    if not m:
        return None
    return m.group(1).strip()


def parse_termcomp_html(path):
    """Map benchmark path (relative to the category directory) to a dict
    of the answers of each column (VBS, tools, previous year)."""
    with open(path, encoding="utf-8") as f:
        s = f.read()
    headers = re.findall(r"<th>([^<\n]*)", s)
    columns = [h.strip() for h in headers[1:] if h.strip() and
               not re.match(r"^[\d,.\s]+$", h)]
    results = {}
    rows = s.split("<tr>")
    for row in rows:
        m = re.search(r"path=([^\"&]+)\"", row)
        if not m:
            continue
        bench = html.unescape(m.group(1)).replace("%2F", "/")
        bench = bench.split("/", 1)[1] if "/" in bench else bench
        cells = re.split(r"<td", row)[2:]
        answers = []
        for c in cells:
            if "display:none" in c:
                continue
            b = re.search(r"<button[^>]*>(.*?)</button>", c, re.S)
            text = b.group(1) if b else c.split(">", 1)[1] if ">" in c else c
            text = re.sub(r"<sup>(.*?)</sup>", r"^\1", text)
            text = re.sub(r"<[^>]+>", "", text)
            text = text.split("\n")[0].strip()
            answers.append(text)
        results[bench] = dict(zip(columns, answers))
    return results


def analyse(path, args, termcomp):
    work = os.path.abspath(args.work_dir)
    stem = os.path.splitext(os.path.basename(path))[0]
    rel = os.path.relpath(path, args.tpdb_root) if args.tpdb_root else path
    tag = re.sub(r"[^A-Za-z0-9_.-]", "_", rel)
    if args.function:
        tag += "." + args.function
    base = os.path.join(work, tag)
    record = {"file": rel}

    if path.endswith(".c"):
        gb = base + ".gb"
        code, _, err, _ = run([args.goto_cc, path, "-o", gb], 300)
        if code != 0:
            record["error"] = "goto-cc failed: " + err.strip()[:200]
            return record
    else:
        gb = path

    function = args.function or choose_function(
        list_functions(args.goto_instrument, gb), stem)
    if not function:
        record["error"] = "no function"
        return record
    record["function"] = function

    ari, koat = base + ".ari", base + ".koat"
    cmd = [args.goto_instrument, gb, "--its-function", function,
           "--show-its", "--export-its-ari", ari, "--export-its-koat", koat]
    cmd += shlex.split(args.its_options)
    code, out, err, secs = run(cmd, 300)
    record["its_seconds"] = round(secs, 2)
    if code != 0:
        record["error"] = "goto-instrument failed: " + (
            err.strip() or out.strip())[-300:]
        return record
    with open(base + ".its.txt", "w") as f:
        f.write(out)
    record["its"] = parse_summary(out)

    if args.koat2:
        for attempt, options in enumerate(
                [args.koat2_options, args.koat2_fallback_options]):
            code, out, err, secs = run(
                expand(args.koat2, args.timeout, work) +
                ["analyse", "-i", koat] + shlex.split(options),
                args.timeout + 30)
            record["koat2_seconds"] = round(secs, 2)
            cls, expr = parse_koat(out, koat_arguments(koat))
            record["koat2_timed_out"] = code in ("timeout", 124)
            if cls is None and record["koat2_timed_out"]:
                record["koat2"] = "timeout"
            elif cls is None:
                record["koat2"] = "error"
                record["koat2_error"] = (
                    err.strip() or out.strip() or "exit code %s" % code)[:300]
                if attempt == 0 and args.koat2_fallback_options:
                    # internal errors of some techniques: retry without them
                    record["koat2_fallback"] = True
                    continue
            else:
                record["koat2"] = cls
                record["koat2_bound"] = expr
            break

    if args.loat:
        code, out, err, secs = run(
            expand(args.loat, args.timeout, work) +
            ["--mode", "complexity"] + shlex.split(args.loat_options) + [ari],
            args.timeout + 30)
        record["loat_seconds"] = round(secs, 2)
        lb = parse_loat(out)
        # LoAT prints its result and may continue to search for a better
        # one until it is stopped; a result printed before the time limit
        # counts
        record["loat_timed_out"] = code in ("timeout", 124)
        if lb is None and record["loat_timed_out"]:
            record["loat"] = "timeout"
        elif lb is None and code == 0:
            # LoAT ends without an answer, e.g. for non-linear updates
            record["loat"] = "none"
        elif lb is None:
            record["loat"] = "error"
            # e.g. exit code 137 if the container ran out of memory
            record["loat_error"] = (
                err.strip() or out.strip() or "exit code %s" % code)[:300]
        else:
            record["loat"] = lb

    ub = degree_key(degree_of_class(record.get("koat2")))
    lb = degree_key(degree_of_class(record.get("loat")))
    if ub is not None and lb is not None:
        record["conflict"] = lb > ub

    if termcomp is not None:
        key = rel
        entry = termcomp.get(key)
        if entry:
            record["termcomp"] = entry
    return record


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("inputs", nargs="+", help="C files or goto binaries")
    parser.add_argument("--function", help="function to analyse")
    parser.add_argument("--goto-cc", default="goto-cc")
    parser.add_argument("--goto-instrument", default="goto-instrument")
    parser.add_argument("--its-options", default="",
                        help="extra goto-instrument options")
    parser.add_argument("--koat2", help="command prefix running KoAT2")
    parser.add_argument(
        "--koat2-options",
        default="-d 3 --local=mprf,twn,twnlog --size=closed --cfr=pe "
                "-r overall")
    parser.add_argument(
        "--koat2-fallback-options",
        default="-d 3 --local=mprf,twn --size=closed --cfr=pe -r overall",
        help="KoAT2 options for a second attempt after an internal error")
    parser.add_argument("--loat", help="command prefix running LoAT")
    parser.add_argument("--loat-options", default="")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--work-dir", default="its-external-work")
    parser.add_argument("--tpdb-root",
                        help="category directory of the inputs, for keys")
    parser.add_argument("--termcomp-html",
                        help="termCOMP per-benchmark result page")
    parser.add_argument("--termcomp-column", default="KoAT",
                        help="column of the termCOMP page to compare with")
    parser.add_argument("--json", help="write results as JSON lines")
    args = parser.parse_args()

    os.makedirs(args.work_dir, exist_ok=True)
    termcomp = parse_termcomp_html(args.termcomp_html) \
        if args.termcomp_html else None

    records = []
    out = open(args.json, "w") if args.json else None
    for path in args.inputs:
        record = analyse(path, args, termcomp)
        records.append(record)
        if out:
            out.write(json.dumps(record) + "\n")
            out.flush()
        its = record.get("its", {})
        tc = record.get("termcomp", {}).get(args.termcomp_column, "")
        print("%-50s %-14s loops %s/%s trans %s/%s  KoAT2 %-10s LoAT %-12s"
              " termCOMP %s%s" % (
                  record["file"][-50:], record.get("function", "-"),
                  its.get("exact_loops", "-"), its.get("loops", "-"),
                  its.get("exact_transitions", "-"),
                  its.get("transitions", "-"),
                  record.get("koat2", "-"), record.get("loat", "-"), tc,
                  "  ERROR " + record["error"] if "error" in record else ""),
              flush=True)
    if out:
        out.close()
    conflicts = [r["file"] for r in records if r.get("conflict")]
    if conflicts:
        print("lower bound above upper bound:", ", ".join(conflicts))
    return 0


if __name__ == "__main__":
    sys.exit(main())
