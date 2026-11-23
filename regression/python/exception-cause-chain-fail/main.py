class Mixin:
    pass


class Busy(Mixin, LookupError):
    pass


class Halt(Exception):
    pass


def lookup(k: int) -> int:
    if k > 3:
        raise Busy("busy")
    return k


def wrapped(k: int) -> int:
    try:
        return lookup(k)
    except LookupError as err:
        raise Halt("halt") from err


n = nondet_int()
__CPROVER_assume(n >= 0 and n < 8)
seen = 0
try:
    wrapped(n)
except Halt as h:
    assert isinstance(h.__cause__, KeyError)
    assert isinstance(h.__cause__, Mixin)
    assert isinstance(h.__cause__, (KeyError, LookupError))
    assert not isinstance(h.__cause__, KeyError)
    assert h.__cause__ is not None
    assert isinstance(h, Exception) and not isinstance(h, str)
    seen = 1
assert seen == 1 or n <= 3

try:
    try:
        raise Halt("a") from KeyError
    except Halt as a:
        raise a
except Halt as b:
    assert isinstance(b.__cause__, KeyError)

try:
    try:
        raise Halt("a") from None
    except Halt as a:
        assert a.__cause__ is None
        raise
except Halt as b:
    assert b.__cause__ is None

try:
    try:
        raise Busy("x")
    except Busy:
        try:
            raise Halt("inner")
        except Halt:
            pass
        raise
except Busy as c:
    assert c.__cause__ is None
    assert isinstance(c, Mixin)

try:
    xs = [1]
    v = xs[n + 2]
except IndexError as d:
    assert d.__cause__ is None
    assert isinstance(d, LookupError)
