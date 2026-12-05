#!/usr/bin/env python3
"""Check CBMC's native Fortran parser against Flang's parser.

For each file, Flang's parse tree of the original source
(`flang-20 -fc1 -fdebug-dump-parse-tree-no-sema`) is compared with
Flang's parse tree of the free-form source that `cbmc --show-parse-tree`
prints. The dump has no source positions, so the two agree exactly when
CBMC's parser classified every statement, split every token and grouped
every expression as Flang did; the printer adds parentheses wherever the
parse tree's grouping differs from what operator precedence gives, so
grouping errors show up as extra Parentheses nodes. Flang preprocesses
with the macros that CBMC predefines instead of its own. Compiler directives
(`!DIR$`, `CDIR$`) are removed from Flang's dump, since the native front
end reads them as comments.

Usage:
  check_native_parser.py [--group legacy|modern|gfortran.dg|all]
                         [--jobs N] [--out DIR] [FILE ...]

Without FILE arguments, the files of the selected group are taken from
$FORTRAN_EVAL/filelist.tsv (see scripts/fortran-frontend-spikes). The
oracle for "valid" is Flang's parser: a file is valid if Flang parses it
without errors.

Environment: CBMC (default build/bin/cbmc of this checkout), FLANG
(default flang-20), FORTRAN_CORPUS, FORTRAN_EVAL.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import resource
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
CBMC = os.environ.get("CBMC", os.path.join(REPO, "build", "bin", "cbmc"))
FLANG = os.environ.get("FLANG", "flang-20")
CORPUS = os.environ.get("FORTRAN_CORPUS", os.path.expanduser("~/fortran-corpus"))
EVAL = os.environ.get("FORTRAN_EVAL", os.path.join(CORPUS, "eval"))
LEGACY = {"fcvs", "slatec", "slatec_chk", "minpack77", "quadpack", "lapack"}
FIXED_SUFFIXES = {".f", ".for", ".ftn", ".f77"}
TIMEOUT = 60
MEMORY_LIMIT = 4 << 30


def limit_memory():
    resource.setrlimit(resource.RLIMIT_AS, (MEMORY_LIMIT, MEMORY_LIMIT))


def run(cmd, cwd):
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                           errors="replace", timeout=TIMEOUT,
                           preexec_fn=limit_memory)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return -1, "", "timeout"


SIGNED_LITERAL = re.compile(
    r"(Signed(?:Int|Real)LiteralConstant(?: -> Real)? = ')([^']*)(')")


HOLLERITH = re.compile(r"(HollerithLiteralConstant -> string = ')(.*)('$)",
                       re.MULTILINE)


def normalise(dump):
    """Flang's dump shows the source text of signed literal constants,
    blanks included (`- 1`); the printer writes `-1`. Flang 20 lower-cases
    the characters of Hollerith constants in free-form source, so these
    are compared without case."""
    dump = SIGNED_LITERAL.sub(
        lambda m: m.group(1) + m.group(2).replace(" ", "") + m.group(3), dump)
    return HOLLERITH.sub(
        lambda m: m.group(1) + m.group(2).lower() + m.group(3), dump)


def without_directives(dump):
    """Remove CompilerDirective subtrees (e.g. from `CDIR$ IVDEP`): the
    native front end treats directives as the comments they are in the
    standard."""
    lines = dump.splitlines()
    kept = []
    skip_depth = None
    for line in lines:
        depth = len(line) - len(line.lstrip("| "))
        if skip_depth is not None:
            if depth > skip_depth:
                continue
            skip_depth = None
        if "CompilerDirective" in line:
            skip_depth = depth
            continue
        kept.append(line)
    return "\n".join(kept) + "\n"


# The macros that CBMC predefines when it preprocesses Fortran on
# x86_64 Linux (src/fortran/fortran_preprocess.cpp, plus the architecture
# macros of src/util/config.cpp), so that Flang's preprocessor takes the
# same paths through #if as CBMC's.
CBMC_MACROS = [
    "__GFORTRAN__=1", "_LANGUAGE_FORTRAN=1", "__GNUC__=14",
    "__GNUC_MINOR__=2", "__GNUC_PATCHLEVEL__=0", '__VERSION__="14.2.0"',
    "__GFC_INT_1__=1", "__GFC_INT_2__=1", "__GFC_INT_8__=1",
    "__GFC_INT_16__=1", "__GFC_REAL_10__=1", "__GFC_REAL_16__=1",
    "__ATOMIC_RELAXED=0", "__ATOMIC_CONSUME=1", "__ATOMIC_ACQUIRE=2",
    "__ATOMIC_RELEASE=3", "__ATOMIC_ACQ_REL=4", "__ATOMIC_SEQ_CST=5",
    "__ORDER_LITTLE_ENDIAN__=1234", "__ORDER_BIG_ENDIAN__=4321",
    "__ORDER_PDP_ENDIAN__=3412", "__BYTE_ORDER__=__ORDER_LITTLE_ENDIAN__",
    "__FLOAT_WORD_ORDER__=__ORDER_LITTLE_ENDIAN__", "__CHAR_BIT__=8",
    "__SIZEOF_SHORT__=2", "__SIZEOF_INT__=4", "__SIZEOF_LONG__=8",
    "__SIZEOF_LONG_LONG__=8", "__SIZEOF_POINTER__=8", "__SIZEOF_SIZE_T__=8",
    "__SIZEOF_FLOAT__=4", "__SIZEOF_DOUBLE__=8", "__SIZEOF_LONG_DOUBLE__=16",
    "__FINITE_MATH_ONLY__=0", "__NO_MATH_ERRNO__=1", "__STDC_HOSTED__=0",
    "_LP64=1", "__LP64__=1", "__x86_64=1", "__x86_64__=1", "__amd64__=1",
    "__amd64=1"]
FLANG_MACROS = ["__flang__", "__flang_major__", "__flang_minor__",
                "__flang_patchlevel__", "__linux__"]
MACRO_OPTIONS = (["-U" + m for m in FLANG_MACROS] +
                 ["-D" + m for m in CBMC_MACROS])


def needs_preprocessing(path):
    """The rule of fortran_needs_preprocessing: an upper-case suffix,
    `.fpp`, or a line starting with `#`."""
    suffix = os.path.splitext(path)[1][1:]
    if suffix != suffix.lower() or suffix == "fpp":
        return True
    with open(path, errors="replace") as f:
        return any(line.startswith("#") for line in f)


def flang_dump(path, form, cwd):
    # without -cpp, Flang handles the directives of a lower-case file
    # but ignores -D
    cpp = ["-cpp"] + MACRO_OPTIONS if needs_preprocessing(path) else []
    rc, out, err = run([FLANG, "-fc1", "-f%s-form" % form] + cpp +
                       ["-fdebug-dump-parse-tree-no-sema", path], cwd)
    if rc != 0 or "error:" in err:
        return None, err.strip().splitlines()[:1]
    return normalise(without_directives(out)), None


def check(path):
    form = "fixed" if os.path.splitext(path)[1].lower() in FIXED_SUFFIXES \
        else "free"
    with tempfile.TemporaryDirectory() as work:
        original, flang_error = flang_dump(path, form, work)
        rc, printed, err = run([CBMC, "--show-parse-tree", "--verbosity", "1",
                                path], work)
        native_ok = rc == 0
        native_error = ""
        if not native_ok:
            lines = [l for l in (printed + err).strip().splitlines()
                     if l != "PARSING ERROR"]
            native_error = lines[0] if lines else "rc=%d" % rc
            # keep the message, not the file and position
            if ": " in native_error and native_error.startswith("file "):
                native_error = native_error.split(": ", 1)[1]
        result = {"file": path, "flang": original is not None,
                  "native": native_ok, "same": None, "detail": native_error}
        if native_ok and original is not None:
            printed_path = os.path.join(work, "printed.f90")
            with open(printed_path, "w") as f:
                f.write(printed)
            reparsed, reparse_error = flang_dump(printed_path, "free", work)
            if reparsed is None:
                result["same"] = False
                result["detail"] = "printed source rejected: %s" % (
                    reparse_error[0] if reparse_error else "?")
            elif reparsed == original:
                result["same"] = True
            else:
                result["same"] = False
                a, b = original.splitlines(), reparsed.splitlines()
                for i, (x, y) in enumerate(zip(a, b)):
                    if x != y:
                        result["detail"] = "line %d: %s | %s" % (
                            i + 1, x.strip(), y.strip())
                        break
                else:
                    result["detail"] = "dump lengths %d and %d" % (
                        len(a), len(b))
        elif not native_ok and original is None:
            result["detail"] = native_error
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--group", default="legacy",
                        choices=["legacy", "modern", "gfortran.dg", "all"])
    parser.add_argument("--jobs", type=int, default=12)
    parser.add_argument("--out", default=None,
                        help="write per-file results to OUT/results.tsv")
    parser.add_argument("files", nargs="*")
    args = parser.parse_args()

    corpus_of = {}
    if args.files:
        files = [os.path.abspath(f) for f in args.files]
        corpus_of = {f: "args" for f in files}
    else:
        files = []
        for line in open(os.path.join(EVAL, "filelist.tsv")):
            name, _, target = line.rstrip("\n").split("\t")
            member = (args.group == "all" or
                      (args.group == "legacy" and name in LEGACY) or
                      (args.group == "gfortran.dg" and name == "gfortran_dg") or
                      (args.group == "modern" and name not in LEGACY and
                       name != "gfortran_dg"))
            if member:
                files.append(target)
                corpus_of[target] = name

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(check, files))

    stats = collections.defaultdict(collections.Counter)
    for r in results:
        s = stats[corpus_of[r["file"]]]
        s["files"] += 1
        if r["flang"]:
            s["valid"] += 1
            if r["native"]:
                s["accepted"] += 1
                s["same" if r["same"] else "different"] += 1
            else:
                s["false rejections"] += 1
        elif r["native"]:
            s["false acceptances"] += 1
    columns = ["files", "valid", "accepted", "same", "different",
               "false rejections", "false acceptances"]
    print("%-14s" % "corpus" + "".join("%18s" % c for c in columns))
    total = collections.Counter()
    for name in sorted(stats):
        print("%-14s" % name + "".join("%18d" % stats[name][c]
                                       for c in columns))
        total.update(stats[name])
    print("%-14s" % "total" + "".join("%18d" % total[c] for c in columns))

    problems = [r for r in results
                if (r["flang"] and (not r["native"] or not r["same"]))
                or (not r["flang"] and r["native"])]
    messages = collections.Counter()
    for r in problems:
        kind = ("false rejection" if r["flang"] and not r["native"] else
                "different" if r["flang"] else "false acceptance")
        messages[(kind, r["detail"][:100])] += 1
    if messages:
        print("\nMost common problems:")
        for (kind, detail), n in messages.most_common(25):
            print("%6d  %-16s %s" % (n, kind, detail))

    if args.out:
        os.makedirs(args.out, exist_ok=True)
        with open(os.path.join(args.out, "results.tsv"), "w") as f:
            for r in results:
                f.write("%s\t%s\t%s\t%s\t%s\n" % (
                    r["file"], "flang-ok" if r["flang"] else "flang-fail",
                    "native-ok" if r["native"] else "native-fail",
                    {True: "same", False: "different", None: "-"}[r["same"]],
                    r["detail"].replace("\t", " ")))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
