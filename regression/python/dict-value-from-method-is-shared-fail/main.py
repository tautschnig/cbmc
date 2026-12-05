d = {}
d.setdefault("k", []).append(1)
assert d["k"] == []
