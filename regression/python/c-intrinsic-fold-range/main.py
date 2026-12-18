# @c_intrinsic's range= keyword: when a math function is called
# with a symbolic argument, the returned value is a nondet
# constrained by the function's range for a finite argument (math_1:
# a nan argument gives nan, an infinite argument of sin or cos raises
# ValueError, exp overflows or underflows to 0 outside a bounded
# argument). The tests below exercise sin / cos / exp via
# 'from math import ...', which routes through the decorator.


def nondet_float() -> float: ...


# sin / cos: range = [-1, 1] for a finite argument.
from math import sin, cos

v = nondet_float()
if -1e300 < v < 1e300:
    x1 = sin(v)
    assert x1 >= -1.0
    assert x1 <= 1.0
    x2 = cos(v)
    assert x2 >= -1.0
    assert x2 <= 1.0


# exp: positive for an argument that neither overflows nor underflows.
from math import exp

w = nondet_float()
if -700.0 < w < 700.0:
    x3 = exp(w)
    assert x3 > 0.0
