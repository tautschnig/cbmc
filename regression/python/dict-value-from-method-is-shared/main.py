def group(ps: list) -> dict:
    out = {}
    for k, v in ps:
        out.setdefault(k, []).append(v)
    return out


d = {}
d.setdefault("k", []).append(1)
d.setdefault("k", []).append(2)
assert d["k"] == [1, 2]
lst = d.setdefault("j", [])
lst.append(3)
assert d["j"] == [3]
e = {"k": [0]}
e.get("k").append(1)
f = e.get("k")
f.append(2)
assert e["k"] == [0, 1, 2]
for v in e.values():
    v.append(3)
for key, v in e.items():
    v.append(4)
assert e["k"] == [0, 1, 2, 3, 4]
g = group([("a", 1), ("b", 2), ("a", 3)])
assert g["a"] == [1, 3]
assert g["b"] == [2]
