# PLR 7.6: unpacking a computed tuple return `x, y = swap(1, 2)` where
# `swap` returns `b, a` (parameter-dependent) and its `-> tuple` annotation
# makes the result a tagged value.
def swap(a: int, b: int) -> tuple:
    return b, a


x, y = swap(1, 2)
assert x == 1
assert y == 1
