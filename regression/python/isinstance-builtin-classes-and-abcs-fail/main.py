from collections import Counter
from collections.abc import Mapping, Sequence
from numbers import Real


class C:
    pass


class D(C):
    pass


def kinds(p):
    return (
        isinstance(p, int),
        isinstance(p, (set, dict)),
        isinstance(p, object),
        isinstance(p, Sequence),
        isinstance(p, Real),
        isinstance(p, int | str),
        isinstance(p, (complex, type(None))),
    )


assert kinds(True) == (True, False, True, False, True, True, False)
assert kinds(3) == (True, False, True, False, True, True, False)
assert kinds(1.5) == (False, False, True, False, True, False, False)
assert kinds(1j) == (False, False, True, False, False, False, True)
assert kinds("s") == (False, False, True, True, False, True, False)
assert kinds([1]) == (False, False, True, True, False, False, False)
assert kinds((1,)) == (False, False, True, True, False, False, False)
assert kinds({1: 2}) == (False, True, True, False, False, False, False)
assert kinds({1, 2}) == (False, False, True, False, False, False, False)
assert kinds(None) == (False, False, True, False, False, False, True)
assert kinds(D()) == (False, False, True, False, False, False, False)
assert isinstance(True, int) and isinstance(D(), C) and isinstance(C(), object)
assert isinstance(Counter(), dict) and isinstance(Counter(), Mapping)
assert not isinstance(b"x", list) and isinstance(b"x", Sequence)
assert isinstance(int, object) and isinstance(int, type) and not isinstance(int, int)
