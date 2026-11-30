def maybe(c: bool):
    return None if c else 3


g = [[1]]
g[0].append(maybe(False))
assert g[0][1] == 3
