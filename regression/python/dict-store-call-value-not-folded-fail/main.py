def five() -> int:
    return 5


d = {"a": 1}
d["c"] = five()
assert d["c"] == 5
assert d["c"] == 0
