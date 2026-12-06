def f(c: bool):
    return 1 if c else "a"


d: dict[str, int] = {}
d[f(True)] = 1
assert "" not in d
