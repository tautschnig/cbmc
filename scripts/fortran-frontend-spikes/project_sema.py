#!/usr/bin/env python3
"""Semantic check of a multi-file project in module-dependency order.

Usage: project_sema.py TOOL DIR [DIR ...]
TOOL: flang | lfortran | gfortran
Files are taken from the staged (preprocessed) copies where they exist.
Prints one line per file: status, file, first error.
"""
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.environ.get("FORTRAN_CORPUS", os.path.expanduser("~/fortran-corpus"))
LF = os.environ.get("LFORTRAN", os.path.expanduser("~/fortran-tools/lfortran-env/bin/lfortran"))
FILELIST = os.path.join(ROOT, "eval", "filelist.tsv")


def staged_map():
    m = {}
    for line in open(FILELIST):
        _, src, target = line.rstrip("\n").split("\t")
        m[src] = target
    return m


def main() -> int:
    tool, dirs = sys.argv[1], sys.argv[2:]
    smap = staged_map()
    files = [t for s, t in smap.items() if any(s.startswith(os.path.abspath(d) + "/") for d in dirs)]
    defs, uses = {}, {}
    for f in files:
        text = open(f, errors="replace").read().lower()
        for m in re.finditer(r"^\s*module\s+(?!procedure\b)(\w+)", text, re.M):
            defs[m.group(1)] = f
        uses[f] = set(re.findall(r"^\s*use\s*(?:,\s*\w+\s*)?(?:::)?\s*(\w+)", text, re.M))
    order, seen = [], set()

    def visit(f, stack=()):
        if f in seen or f in stack:
            return
        for u in uses[f]:
            if u in defs and defs[u] != f:
                visit(defs[u], stack + (f,))
        seen.add(f)
        order.append(f)

    for f in sorted(files):
        visit(f)
    moddir = tempfile.mkdtemp()
    ok = 0
    for f in order:
        fixed = f.endswith((".f", ".for"))
        if tool == "flang":
            cmd = ["flang-20", "-fc1", "-fsyntax-only", "-module-dir", moddir, "-I", moddir,
                   "-ffixed-form" if fixed else "-ffree-form", f]
        elif tool == "gfortran":
            cmd = ["gfortran-14", "-fsyntax-only", "-J", moddir, "-I", moddir,
                   "-ffixed-form" if fixed else "-ffree-form", f]
        else:  # lfortran: -c writes the .mod files used by later files
            obj = os.path.join(moddir, os.path.basename(f) + ".o")
            cmd = [LF, "-c", "-J", moddir, "-I", moddir, "--implicit-typing", "--implicit-interface",
                   "-o", obj] + (["--fixed-form"] if fixed else []) + [f]
        r = subprocess.run(cmd, capture_output=True, text=True, cwd=moddir, timeout=120)
        err = next((l for l in (r.stderr + r.stdout).splitlines() if "error" in l.lower()), "")
        status = "ok" if r.returncode == 0 and "error:" not in r.stderr else "fail"
        ok += status == "ok"
        print(f"{status}\t{os.path.relpath(f, ROOT)}\t{err[:110]}")
    print(f"# {tool}: {ok}/{len(order)} files ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
