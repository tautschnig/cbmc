def maybe(c: bool):
    return None if c else 3


def word(c: bool):
    return "w" if c else 3


xs = [1]
xs.append(maybe(True))
xs.append(maybe(False))
assert xs[1] is None and xs[2] == 3

ws = [1.5]
ws.append(word(True))
assert ws[1] == "w"

d = {"a": 1}
d["b"] = maybe(True)
d["c"] = maybe(False)
assert d["b"] is None and d["c"] == 3

x = 1
x = maybe(True)
assert x is None
assert xs[1] == 0
