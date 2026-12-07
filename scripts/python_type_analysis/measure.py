"""Measure what the type analysis would let the converter drop: the
converted program's instructions that test a type tag, per source line,
against the analysis' precision on the expressions of that line.

usage: measure.py FILE GOTO_DUMP
Prints counts only (no source text).
"""

import ast
import collections
import json
import re
import sys

sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
import tyan  # noqa: E402


def kind(d):
    if d[0] in ('inst', 'class'):
        return d
    if d[0] in ('func', 'bmeth', 'cmeth', 'bimeth', 'builtin'):
        return ('callable',)
    return (d[0],)


def precise(an, v, depth=2):
    """One kind of value, and for containers one kind of element."""
    if not v or tyan.ANY in v:
        return False
    ks = {kind(d) for d in v}
    if len(ks) != 1:
        return False
    if depth <= 0:
        return True
    for d in v:
        if d[0] in ('list', 'set', 'iter'):
            o = an.heap[d[1]]
            if o.elems and not precise(an, o.elems, depth - 1):
                return False
        elif d[0] == 'tuple':
            o = an.heap[d[1]]
            if o.comps is not None:
                if not all(precise(an, c, depth - 1) or not c
                           for c in o.comps):
                    return False
            elif o.elems and not precise(an, o.elems, depth - 1):
                return False
        elif d[0] == 'dict':
            o = an.heap[d[1]]
            if o.recok and not o.escaped and o.rec:
                if not all(precise(an, x, depth - 1) for x in
                           o.rec.values()):
                    return False
            elif o.vals and not precise(an, o.vals, depth - 1):
                return False
            if o.keys and not precise(an, o.keys, depth - 1):
                return False
    return True


def main():
    path, dump = sys.argv[1], sys.argv[2]
    base = sys.argv[3] if len(sys.argv) > 3 else path.split('/')[-1]
    src = open(path).read()
    an = tyan.analyze_source(src)
    lines_all = collections.Counter()
    lines_imprecise = collections.Counter()
    nexpr = nprec = 0
    for nid, v in an.exprs.items():
        n = an.nodes[nid]
        if not isinstance(n, (ast.Name, ast.Attribute, ast.Subscript,
                              ast.Call)):
            continue
        nexpr += 1
        ok = precise(an, v)
        nprec += ok
        for ln in range(n.lineno, (n.end_lineno or n.lineno) + 1):
            lines_all[ln] += 1
            if not ok:
                lines_imprecise[ln] += 1
    tags = collections.Counter()
    cur = None
    for l in open(dump):
        m = re.search(r'// \d+ file (\S+) line (\d+)', l)
        if m:
            cur = int(m.group(2)) if m.group(1).endswith(base) else None
            continue
        if cur is not None and '__tag' in l and re.match(
                r'^\s*(\d+:)?\s*[A-Z_]+ ', l):
            tags[cur] += 1
    total = sum(tags.values())
    resolvable = sum(c for ln, c in tags.items()
                     if lines_all[ln] and not lines_imprecise[ln])
    no_expr = sum(c for ln, c in tags.items() if not lines_all[ln])
    top = sorted(tags.items(), key=lambda kv: -kv[1])[:12]
    print(json.dumps({
        'iterations': an.iterations,
        'expressions': nexpr, 'precise': nprec,
        'tag_instructions_on_file_lines': total,
        'on_lines_all_precise': resolvable,
        'on_lines_without_analysed_expr': no_expr,
        'top_lines': [[ln, c, lines_all[ln], lines_imprecise[ln]]
                      for ln, c in top]}))


if __name__ == '__main__':
    main()
