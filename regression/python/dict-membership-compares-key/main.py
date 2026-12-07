def f(c: bool):
    return 1 if c else "a"


d = {"a": 1}
assert f(True) not in d
assert f(False) in d
e = {1: "x", 2: "y"}
assert 1.0 in e
assert 1.5 not in e
assert True in e
k = 2.0
assert e[k] == "y"
assert k in e
assert 1.0 in (1, 2)
assert f(False) in ("a", 2)
