class P:
    pass


xs = [1]
o = P()
o.s = xs
ys = o.s
ys.append(9)
assert not (len(xs) == 2 and xs[1] == 9)
d = {"a": 1}
q = P()
q.m = d
e = q.m
e["z"] = 9
assert len(d) == 2 and d["z"] == 9
