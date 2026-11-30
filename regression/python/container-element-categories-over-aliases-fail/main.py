def mark(ys: list) -> None:
    ys.append(None)


def tag(ys: list[int]) -> None:
    ys.append("t")


def put(d: dict, k: str) -> None:
    d[k] = None


def make():
    zs = [1]
    return zs


xs = [1, 2]
xs.append(None)
assert xs[2] is None and xs[0] == 1

a = [1, 2]
b = a
b.append(None)
assert a[2] is None and len(a) == 3

p = [3]
mark(p)
assert p[1] is None and p[0] == 3

q = [4]
tag(q)
assert q[1] == "t" and q[0] == 4
assert q[1] == 0

d = {"a": 1}
d["b"] = None
assert d["b"] is None and d["a"] == 1 and d.get("c") is None

m = {"a": 1}
put(m, "b")
assert m["b"] is None and m["a"] == 1

e: dict[str, int] = {"a": 1}
v = e.setdefault("b")
assert v is None and e["b"] is None

r = make()
r.append(None)
assert r[1] is None and r[0] == 1
