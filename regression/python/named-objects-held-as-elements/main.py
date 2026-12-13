def f():
    a = []
    rows = [a for _ in range(2)]
    rows[1].append(7)
    return a


a = [1]
rows = [a for i in range(2)]
rows[0].append(2)
assert rows[1] == [1, 2]
assert a == [1, 2]
assert f() == [7]
d = {"k": 1}
pair = [d, d]
pair[0]["k"] = 5
assert d["k"] == 5
assert pair[1]["k"] == 5
e = {"k": 1}
es = [e for i in range(3) if i != 1]
es[0]["k"] = 6
assert e["k"] == 6
assert len(es) == 2
