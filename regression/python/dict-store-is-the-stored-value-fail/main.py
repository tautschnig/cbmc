n = "a"
d = {"x": 1}
d["k"] = n
n = "b"
assert d["k"] == "b"
