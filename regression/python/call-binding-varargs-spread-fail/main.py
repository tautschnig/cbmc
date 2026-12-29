def f(a, *r):
    return (a, r)


def g(a, *, k):
    return (a, k)


def h(a, /, b):
    return (a, b)


def v(*r, **kw):
    return (r, kw)


k = 0
try:
    f()
except TypeError:
    k += 1
try:
    f(1, a=1)
except TypeError:
    k += 1
try:
    g(**{"a": 1})
except TypeError:
    k += 1
try:
    h(**{"a": 1, "b": 2})
except TypeError:
    k += 1
assert not (k == 4)
assert f(1, 2) == (1, (2,)) and f(1) == (1, ())
assert isinstance(v(1, 2)[0], tuple) and v(1, 2)[0] == (1, 2)
