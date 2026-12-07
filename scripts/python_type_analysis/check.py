"""Check the type analysis against CPython: run a program with every
analysed load and call wrapped in a check that its value is one the
analysis predicted. Prints one JSON line.

usage: check.py FILE [RUNS]
"""

import ast
import json
import random
import sys
import types

sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
import tyan  # noqa: E402

sys.setrecursionlimit(5000)


class AssumeFail(Exception):
    pass


def describe(v):
    t = type(v)
    if t in (list, tuple, set, frozenset):
        inner = sorted({type(x).__name__ for x in list(v)[:8]})
        return '%s[%s]' % (t.__name__, ','.join(inner))
    if t is dict:
        inner = sorted({type(x).__name__ for x in list(v.values())[:8]})
        return 'dict[%s]' % ','.join(inner)
    return t.__name__


class Checker:
    def __init__(self, an):
        self.an = an
        self.preds = []
        self.violations = {}
        self.checks = 0
        self.hit = set()

    def match(self, v, preds, depth=2):
        if tyan.ANY in preds:
            return True
        for d in preds:
            if self.match1(v, d, depth):
                return True
        return False

    def match1(self, v, d, depth):
        t = type(v)
        k = d[0]
        if d == tyan.INT:
            return t is int
        if d == tyan.BOOL:
            return t is bool
        if d == tyan.FLOAT:
            return t is float
        if d == tyan.STR:
            return t is str
        if d == tyan.NONE:
            return v is None
        if d == tyan.BYTES:
            return t is bytes
        if d == tyan.COMPLEX:
            return t is complex
        if k in ('list', 'tuple', 'set', 'dict'):
            want = {'list': (list,), 'tuple': (tuple,),
                    'set': (set, frozenset), 'dict': (dict,)}[k]
            if t not in want:
                return False
            if depth <= 0:
                return True
            o = self.an.heap.get(d[1])
            if o is None:
                return False
            if k == 'dict':
                for i, (kk, vv) in enumerate(v.items()):
                    if i >= 12:
                        break
                    if not self.match(kk, o.keys, depth - 1):
                        return False
                    if o.recok and not o.escaped and isinstance(kk, str):
                        if not self.match(vv, o.rec.get(kk, set()),
                                          depth - 1):
                            return False
                    elif not self.match(vv, o.vals, depth - 1):
                        return False
                return True
            if k == 'tuple' and o.comps is not None and \
                    len(o.comps) == len(v):
                return all(self.match(x, c, depth - 1)
                           for x, c in zip(v, o.comps))
            for i, x in enumerate(v):
                if i >= 12:
                    break
                if not self.match(x, o.elems, depth - 1):
                    return False
            return True
        if k == 'iter':
            return hasattr(v, '__iter__') or hasattr(v, '__next__')
        if k == 'gen':
            return isinstance(v, types.GeneratorType)
        if k == 'inst':
            return t.__name__ == d[1] and t.__module__ == '__main__'
        if k in ('func', 'bmeth', 'cmeth', 'builtin', 'bimeth'):
            return callable(v)
        if k == 'class':
            return isinstance(v, type) and v.__name__ == d[1]
        if k == 'module':
            return isinstance(v, types.ModuleType)
        if k == 'super':
            return t is super
        return False

    def chk(self, v, idx):
        self.checks += 1
        self.hit.add(idx)
        node, preds = self.preds[idx]
        if not self.match(v, preds):
            key = (node.lineno, node.col_offset, type(node).__name__)
            if key not in self.violations:
                self.violations[key] = (sorted(map(str, preds))[:6],
                                        describe(v))
        return v


class Wrap(ast.NodeTransformer):
    def __init__(self, checker):
        self.c = checker

    def wrap(self, node):
        preds = self.c.an.exprs.get(id(node))
        if preds is None:
            return node
        idx = len(self.c.preds)
        self.c.preds.append((node, frozenset(preds)))
        new = ast.Call(func=ast.Name(id='tychk_q9', ctx=ast.Load()),
                       args=[node, ast.Constant(value=idx)], keywords=[])
        return ast.copy_location(new, node)

    def visit_Name(self, node):
        if isinstance(node.ctx, ast.Load) and node.id != 'super':
            return self.wrap(node)
        return node

    def visit_Attribute(self, node):
        self.generic_visit(node)
        if isinstance(node.ctx, ast.Load):
            return self.wrap(node)
        return node

    def visit_Subscript(self, node):
        self.generic_visit(node)
        if isinstance(node.ctx, ast.Load):
            return self.wrap(node)
        return node

    def visit_Call(self, node):
        if isinstance(node.func, ast.Name) and node.func.id == 'super':
            for a in node.args:
                self.visit(a)
            return node
        self.generic_visit(node)
        return self.wrap(node)


def nondet_prelude(g, rnd):
    def n_int(*a):
        return rnd.choice([0, 1, -1, 2, 3, 7, 16, 255, -100, 1000,
                           rnd.randint(-50, 50)])

    def n_bool(*a):
        return rnd.random() < 0.5

    def n_str(*a):
        return rnd.choice(['', 'a', 'ab', 'xyz', 'Q', 'QR', '0x10',
                           '0123456789abcdef0123'])

    def n_float(*a):
        return rnd.choice([0.0, 1.5, -2.0, 3.25])

    def assume(c, *a):
        if not c:
            raise AssumeFail()

    for n in ('nondet_int', 'nondet_uint', 'nondet_long'):
        g[n] = n_int
    g['nondet_bool'] = n_bool
    g['nondet_string'] = n_str
    g['nondet_str'] = n_str
    g['nondet_float'] = n_float
    g['nondet_bytes'] = lambda *a: rnd.choice([b'', b'a', b'xyz'])
    g['nondet_complex'] = lambda *a: rnd.choice([0j, 1 + 2j])
    g['__CPROVER_assume'] = assume
    g['__VERIFIER_assume'] = assume


def main():
    path = sys.argv[1]
    runs = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    src = open(path).read()
    out = {'file': path}
    try:
        tree = ast.parse(src)
        an = tyan.Analysis(tree, path)
        out['iterations'] = an.run()
    except Exception as ex:  # noqa: BLE001
        out['status'] = 'analysis-error: %s: %s' % (type(ex).__name__,
                                                    str(ex)[:80])
        print(json.dumps(out))
        return
    c = Checker(an)
    tree = Wrap(c).visit(tree)
    ast.fix_missing_locations(tree)
    code = compile(tree, path, 'exec')
    statuses = []
    for r in range(runs):
        g = {'__name__': '__main__', 'tychk_q9': c.chk}
        nondet_prelude(g, random.Random(r))
        import io
        real = sys.stdout
        sys.stdout = io.StringIO()
        try:
            exec(code, g)
            statuses.append('ok')
        except AssumeFail:
            statuses.append('assume')
        except SystemExit:
            statuses.append('exit')
        except (ImportError, ModuleNotFoundError):
            statuses.append('import-error')
            break
        except NameError as ex:
            statuses.append('name-error')
            if 'nondet' not in str(ex):
                pass
            break
        except AssertionError:
            statuses.append('assertion')
        except RecursionError:
            statuses.append('recursion')
        except Exception as ex:  # noqa: BLE001
            statuses.append('exc:' + type(ex).__name__)
        finally:
            sys.stdout = real
    out['status'] = ','.join(sorted(set(statuses)))
    out['checks'] = c.checks
    out['sites'] = len(c.preds)
    out['sites_hit'] = len(c.hit)
    out['lines_hit'] = sorted({c.preds[i][0].lineno for i in c.hit})
    out['violations'] = [[k[0], k[1], k[2], v[0], v[1]]
                         for k, v in sorted(c.violations.items())]
    print(json.dumps(out))


if __name__ == '__main__':
    main()
