d = {"k": 1}
try:
    d["k"] = 2
    raise ValueError
except ValueError:
    assert not (d["k"] == 2)
s = "a"
try:
    s = "b"
    raise KeyError
except KeyError:
    assert s == "b"
t = "a"
try:
    t = "b"
except KeyError:
    t = "c"
else:
    assert t == "b"
finally:
    assert t != "c"
e = {"k": 1}
try:
    pass
finally:
    e["k"] = 5
assert e["k"] == 5
u = "a"
try:
    u = "b"
except KeyError:
    pass
finally:
    u = u + "x"
assert u == "bx"
