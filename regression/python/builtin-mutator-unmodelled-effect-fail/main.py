def mk(n):
    e = {}
    for i in range(n):
        e["c"] = i
    return e


d = {"a": 1}
d.update(mk(2))
s = {1}
s.update([2])
assert "c" not in d or 2 not in s
