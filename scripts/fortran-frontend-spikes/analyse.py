#!/usr/bin/env python3
"""Summarise results.tsv per corpus and tool.

The oracle for "valid input" is gfortran-sema (gfortran 14, -std=legacy):
files gfortran rejects (for example gfortran.dg tests that expect an
error) are excluded from the parser rates, so a parser is not blamed for
rejecting invalid code.

Usage: analyse.py [results.tsv ...]   (later files override earlier ones
for the same tool and file, e.g. a re-run of one tool)
"""
import collections
import os
import re
import statistics
import sys

EVAL = os.environ.get("FORTRAN_EVAL", os.path.join(os.environ.get("FORTRAN_CORPUS", os.path.expanduser("~/fortran-corpus")), "eval"))
ALL_TOOLS = ["flang-parse", "flang-sema", "flang-helper", "lfortran-parse",
             "lfortran-sema", "fparser-parse"]
# Corpus groups used in section 6.1 of the plan.
LEGACY = {"fcvs", "slatec", "slatec_chk", "minpack77", "quadpack", "lapack"}
GROUPS = [
    ("legacy", lambda c: c in LEGACY),
    ("modern", lambda c: c not in LEGACY and c != "gfortran_dg"),
    ("gfortran.dg", lambda c: c == "gfortran_dg"),
    ("all", lambda c: True),
]


def main() -> int:
    corpus_of = {}
    for line in open(os.path.join(EVAL, "filelist.tsv")):
        name, _, target = line.rstrip("\n").split("\t")
        corpus_of[target] = name
    res = {}
    for path in sys.argv[1:] or [os.path.join(EVAL, "results.tsv")]:
        for line in open(path):
            parts = line.rstrip("\n").split("\t")
            if len(parts) < 4:
                continue
            tool, status, secs, f = parts[:4]
            msg = parts[4] if len(parts) > 4 else ""
            res[(tool, f)] = (status, float(secs), msg)

    present = {t for t, _ in res}
    TOOLS = [t for t in ALL_TOOLS if t in present]
    corpora = list(dict.fromkeys(corpus_of.values()))
    print(f"{'corpus':14s} {'files':>6s} {'gf-ok':>6s} | " + " ".join(f"{t:>14s}" for t in TOOLS))
    total = collections.Counter()
    for c in corpora + ["ALL"]:
        files = [f for f, n in corpus_of.items() if c == "ALL" or n == c]
        valid = [f for f in files if res.get(("gfortran-sema", f), ("?",))[0] == "ok"]
        cells = []
        for t in TOOLS:
            ok = sum(1 for f in valid if res.get((t, f), ("?",))[0] == "ok")
            cells.append(f"{ok:6d} {100.0 * ok / len(valid) if valid else 0:6.1f}%")
        print(f"{c:14s} {len(files):6d} {len(valid):6d} | " + " ".join(f"{x:>14s}" for x in cells))

    print("\nAccepted / valid files per corpus group:")
    for g, member in GROUPS:
        valid = [f for f, n in corpus_of.items() if member(n)
                 and res.get(("gfortran-sema", f), ("?",))[0] == "ok"]
        cells = []
        for t in TOOLS:
            ok = sum(1 for f in valid if res.get((t, f), ("?",))[0] == "ok")
            cells.append(f"{t}={ok} ({100.0 * ok / len(valid) if valid else 0:.1f}%)")
        print(f"  {g:12s} {len(valid):6d}  " + "  ".join(cells))

    print("\nMedian / max seconds per file (valid files):")
    valid_all = [f for f in corpus_of if res.get(("gfortran-sema", f), ("?",))[0] == "ok"]
    for t in ["gfortran-sema"] + TOOLS:
        ts = [res[(t, f)][1] for f in valid_all if (t, f) in res]
        if ts:
            print(f"  {t:15s} median {statistics.median(ts):5.2f}  max {max(ts):6.2f}  n={len(ts)}")

    print("\nTop failure messages on valid files (normalised):")
    for t in TOOLS:
        msgs = collections.Counter()
        for f in valid_all:
            st, _, msg = res.get((t, f), ("?", 0, ""))
            if st != "ok":
                norm = re.sub(r"'[^']*'|\"[^\"]*\"|\b\d+\b", "_", msg).strip()[:90]
                msgs[(st, norm)] += 1
        print(f"  {t}: {sum(msgs.values())} failures")
        for (st, m), n in msgs.most_common(8):
            print(f"    {n:5d} {st:7s} {m}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
