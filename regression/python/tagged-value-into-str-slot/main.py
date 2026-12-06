def f(c: bool):
    return 1 if c else "a"


d: dict[str, int] = {}
d[f(False)] = 1
assert d["a"] == 1
assert d.get(f(False)) == 1
