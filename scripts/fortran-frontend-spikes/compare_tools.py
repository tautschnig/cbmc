#!/usr/bin/env python3
"""Cross-tabulate the status of two tool modes over all files.

Usage: compare_tools.py TOOL_A TOOL_B results.tsv [results.tsv ...]
(later files override earlier ones for the same tool and file). Prints
the count of each (status A, status B) pair, then the files on which the
two disagree. Used for the helper-versus-driver comparison in section
6.1 of the plan: compare_tools.py flang-sema flang-helper ...
"""
import collections
import sys


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__, file=sys.stderr)
        return 2
    a, b = sys.argv[1], sys.argv[2]
    status = {}
    for path in sys.argv[3:]:
        for line in open(path):
            parts = line.rstrip("\n").split("\t")
            if len(parts) >= 4 and parts[0] in (a, b):
                status[(parts[0], parts[3])] = parts[1]
    files = sorted({f for _, f in status})
    pairs = collections.Counter(
        (status.get((a, f), "?"), status.get((b, f), "?")) for f in files)
    for (sa, sb), n in pairs.most_common():
        print(f"{n:6d}  {a}={sa}  {b}={sb}")
    print()
    for f in files:
        sa, sb = status.get((a, f), "?"), status.get((b, f), "?")
        if (sa == "ok") != (sb == "ok"):
            print(f"{sa}\t{sb}\t{f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
