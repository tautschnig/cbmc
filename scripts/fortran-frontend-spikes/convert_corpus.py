#!/usr/bin/env python3
"""Convert each corpus file with `cbmc --show-goto-functions` and classify
the outcome: converted, an error that CBMC reports, a parse error, a
crash, or running out of time or memory (plan section 8.4).

Each conversion runs alone, with a limit on its address space, so a
file whose conversion needs too much memory is reported as "memout"
rather than taking down the others.

Usage: convert_corpus.py CBMC OUT_DIR [--jobs N] [--timeout S]
                         [--address-space KIB]

Writes OUT_DIR/results.json, one entry per file of eval/filelist.tsv,
and prints the counts of outcomes and the most common messages, with
quoted names replaced by 'X'.
"""
import argparse
import collections
import concurrent.futures
import json
import os
import re
import subprocess

EVAL = os.environ.get(
    "FORTRAN_EVAL",
    os.path.join(
        os.environ.get("FORTRAN_CORPUS", os.path.expanduser("~/fortran-corpus")),
        "eval"))


def convert(cbmc, entry, timeout, address_space):
    corpus, _, path = entry
    try:
        process = subprocess.run(
            ["sh", "-c",
             'ulimit -v "$2" && exec "$0" --show-goto-functions "$1"',
             cbmc, path, str(address_space)],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, timeout=timeout,
            cwd=os.path.dirname(path))
    except subprocess.TimeoutExpired:
        return {"file": path, "corpus": corpus, "outcome": "timeout",
                "detail": ""}
    text = process.stdout.decode("latin-1")
    code = process.returncode
    detail = ""
    if code == 0:
        outcome = "converted"
    elif "std::bad_alloc" in text or "Out of memory" in text:
        outcome = "memout"
    elif "Invariant check failed" in text or code not in (0, 6):
        outcome = "crash"
        match = (re.search(r"Reason: (.*)", text)
                 or re.search(r"File: (.*)", text))
        detail = (match.group(1) if match else "exit %d" % code)[:200]
    elif "PARSING ERROR" in text:
        outcome = "parse-error"
    else:
        outcome = "error"
        lines = [line for line in text.splitlines()
                 if re.search(r"line \d+ column \d+:", line)]
        detail = (re.sub(r"^.*column \d+: ", "", lines[0]) if lines
                  else (text.splitlines()[-2:] or [""])[0])
        detail = re.sub(r"'[^']*'", "'X'", detail)[:120]
    return {"file": path, "corpus": corpus, "outcome": outcome,
            "detail": detail}


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("cbmc")
    parser.add_argument("out")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--timeout", type=int, default=120,
                        help="seconds per file")
    parser.add_argument("--address-space", type=int, default=2 * 1024 * 1024,
                        help="KiB of address space per conversion")
    args = parser.parse_args()
    # each conversion runs in the directory of its file
    cbmc = os.path.abspath(args.cbmc) if os.sep in args.cbmc else args.cbmc
    with open(os.path.join(EVAL, "filelist.tsv")) as filelist:
        entries = [line.rstrip("\n").split("\t") for line in filelist]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(
            lambda e: convert(cbmc, e, args.timeout, args.address_space),
            entries))
    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, "results.json"), "w") as out:
        json.dump(results, out, indent=0)
    print(collections.Counter(r["outcome"] for r in results))
    for kind in ("crash", "error"):
        counts = collections.Counter(
            r["detail"] for r in results if r["outcome"] == kind)
        print("==", kind)
        for detail, n in counts.most_common(40):
            print(n, detail)


if __name__ == "__main__":
    main()
