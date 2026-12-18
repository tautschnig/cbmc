def h(x: float) -> str:
    return x.hex()


def ii(x: float) -> bool:
    return x.is_integer()


def ar(x: float):
    return x.as_integer_ratio()


assert not ((1.5).hex() == "0x1.8000000000000p+0" and (-0.0).hex() == "-0x0.0p+0" and (5e-324).hex() == "0x0.0000000000001p-1022")
assert (2.5).is_integer() is False and (3.0).is_integer()
assert ii(3.0) and not ii(2.5) and not ii(float("inf"))
assert (0.1).as_integer_ratio() == (3602879701896397, 36028797018963968)
n, d = ar(-2.5)
assert d > 0 and n < 0
