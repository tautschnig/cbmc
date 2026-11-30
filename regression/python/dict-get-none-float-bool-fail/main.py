d = {"a": 1.5}
e = {"a": True}
k = nondet_str()
r = d.get(k)
assert r is None or r == 1.5
assert r is not None
assert d.get("b") is None
assert e.get("b") is None
assert e.get("a") is True
