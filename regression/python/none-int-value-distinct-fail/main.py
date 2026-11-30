def is_none(x: int) -> bool:
    return x is None


big = -(2**62)
xs = [big, 1]
assert big is not None
assert big
assert None not in xs
assert not is_none(-4611686018427387904)
assert isinstance(big, int)
assert big is None
