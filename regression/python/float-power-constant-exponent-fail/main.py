def f9(x: float) -> float:
    return x ** 9


# CPython (glibc pow): -1624289.1784210429; the product rounded at every
# step is -1624289.1784210426.
assert f9(-4.898619485211566) != -1624289.1784210429
