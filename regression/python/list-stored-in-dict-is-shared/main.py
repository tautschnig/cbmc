def put(d: dict, xs: list) -> None:
    d["k"] = xs


class C:
    def __init__(self):
        self.m = {}

    def add(self, k: str, xs: list) -> None:
        self.m[k] = xs


xs = [0]
d = {}
d["k"] = xs
xs.append(1)
assert d["k"] == [0, 1]
d["k"].append(2)
assert xs == [0, 1, 2]
ys = d["k"]
ys.append(3)
assert len(xs) == 4
xs = [5]
assert d["k"] == [0, 1, 2, 3]
assert xs == [5]
zs = [0]
e = {}
put(e, zs)
zs.append(1)
assert e["k"] == [0, 1]
c = C()
ws = [0]
c.add("a", ws)
ws.append(2)
assert c.m["a"] == [0, 2]
