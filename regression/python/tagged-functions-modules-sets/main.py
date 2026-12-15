import os
import sys


def g():
    return 1


def is_none(m):
    return m is None


v = [g, {1}, set(), 2]
assert v[0] and v[1] and not v[2]
assert isinstance(v[1], set) and not isinstance(v[1], int)
assert 1 in v[1] and 2 not in v[1]
assert sys is not None and not is_none(sys) and sys
assert sys == sys and os != sys
