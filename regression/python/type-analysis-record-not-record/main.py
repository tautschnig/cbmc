def first(*a):
    return a[0]["k"]


def get(r):
    return r["k"]


d = {"k": 2}
assert first(d) == 2
e = {"k": 1}
e["k"] = 3
assert get(e) == 3
a = [1]
f = {"k": a}
a = [2]
assert f["k"][0] == 1
