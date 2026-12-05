#!/usr/bin/env python3
"""Build eval/filelist.tsv: corpus <TAB> original path <TAB> file to parse.

Files with an upper-case suffix (.F, .F90, ...) are run through
`gfortran-14 -E -cpp -P` into eval/staged/ with a lower-case suffix,
because only gfortran and flang preprocess by themselves. `.fypp`
templates (stdlib) are skipped: they need the fypp preprocessor.
"""
import os
import subprocess
import sys

ROOT = os.environ.get("FORTRAN_CORPUS", os.path.expanduser("~/fortran-corpus"))
CORPORA = {
    "fcvs": "FCVS_95",
    "slatec": "netlib/slatec",
    "slatec_chk": "netlib/slatec_chk",
    "minpack77": "netlib/minpack",
    "quadpack": "netlib/quadpack",
    "lapack": "lapack",
    "minpack_mod": "minpack-mod",
    "json_fortran": "json-fortran",
    "fpm": "fpm",
    "stdlib": "stdlib",
    "dataracebench": "dataracebench",
    "civl": "civl_tacas22/examples",
    "gfortran_dg": "gcc-gfortran-tests/gcc/testsuite/gfortran.dg",
}
FIXED = {".f", ".for", ".ftn", ".f77"}
FREE = {".f90", ".f95", ".f03", ".f08", ".f18", ".f23"}
STAGE = os.path.join(ROOT, "eval", "staged")


def main() -> int:
    out = open(os.path.join(ROOT, "eval", "filelist.tsv"), "w")
    counts = {}
    for name, rel in CORPORA.items():
        base = os.path.join(ROOT, rel)
        for d, dirs, files in os.walk(base):
            dirs[:] = [x for x in dirs if x != ".git"]
            for f in sorted(files):
                stem, ext = os.path.splitext(f)
                low = ext.lower()
                if low not in FIXED | FREE:
                    continue
                src = os.path.join(d, f)
                target = src
                if ext != low:  # needs cpp
                    target = os.path.join(STAGE, name, os.path.relpath(d, base), stem + low)
                    os.makedirs(os.path.dirname(target), exist_ok=True)
                    form = "-ffixed-form" if low in FIXED else "-ffree-form"
                    r = subprocess.run(["gfortran-14", "-E", "-cpp", "-P", form, src, "-o", target],
                                       capture_output=True, timeout=60)
                    if r.returncode != 0:
                        continue
                out.write(f"{name}\t{src}\t{target}\n")
                counts[name] = counts.get(name, 0) + 1
    for k, v in counts.items():
        print(f"{k:14s} {v:6d}")
    print(f"{'total':14s} {sum(counts.values()):6d}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
