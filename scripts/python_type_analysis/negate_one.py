#!/usr/bin/env python3
"""The program with its assertion at line LINE negated and every other
assertion's test evaluated as an expression statement (its side effects and
exceptions kept, its failure no longer cutting paths), line numbers kept.

usage: negate_one.py PROGRAM.py LINE > VARIANT.py
       negate_one.py PROGRAM.py        (prints the assertion lines)
"""
import ast
import sys


def assert_lines(src):
    return sorted(a.lineno for a in ast.walk(ast.parse(src))
                  if isinstance(a, ast.Assert))


def negate(src, line):
    lines = src.split("\n")
    asserts = [a for a in ast.walk(ast.parse(src)) if isinstance(a, ast.Assert)]
    for a in sorted(asserts, key=lambda a: -a.lineno):
        first = lines[a.lineno - 1]
        indent = first[:len(first) - len(first.lstrip())]
        test = " ".join(ast.get_source_segment(src, a.test).split())
        new = [indent + ("assert not (%s)" % test if a.lineno == line
                         else "(%s)" % test)]
        new += [""] * (a.end_lineno - a.lineno)
        lines[a.lineno - 1:a.end_lineno] = new
    return "\n".join(lines)


if __name__ == "__main__":
    text = open(sys.argv[1]).read()
    if len(sys.argv) == 2:
        print(" ".join(map(str, assert_lines(text))))
    else:
        print(negate(text, int(sys.argv[2])))
