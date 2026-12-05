a = [1, 2]
a.pop()
assert (a, 1) == ([1], 1)
assert {"k": a} == {"k": [1]}
assert {"k": a} != {"k": [2]}
d = {"k": [0], "j": "s"}
del d["j"]
assert d == {"k": [0]}
assert (1, "x") == (1, "x")
assert {"a": 1, "b": 2} == {"b": 2, "a": 1}
