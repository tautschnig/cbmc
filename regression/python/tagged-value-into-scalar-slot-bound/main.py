def maybe(c: bool):
    return None if c else 3


g = [[1]]
g[0].append(maybe(True))
assert g[0][1] == 0
