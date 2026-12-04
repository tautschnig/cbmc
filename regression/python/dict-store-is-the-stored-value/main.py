def put(m: dict) -> None:
    m["k"] = "z"


n = "a"
d = {"x": 1}
d["k"] = n
n = "b"
assert d["k"] == "a"
f = 2.5
d["f"] = f
f = 7.5
assert d["f"] == 2.5
e = d
e["k"] = "c"
assert d["k"] == "c"
d.update({"k": "q"})
assert d["k"] == "q"
put(d)
assert d["k"] == "z"
assert d["x"] == 1
