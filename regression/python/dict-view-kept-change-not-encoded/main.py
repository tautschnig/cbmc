d = {"a": 1}
n = len(d.keys())
k = d.keys()
d["b"] = 2
assert n == 1
assert len(k) == 2
