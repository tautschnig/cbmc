x = ["b"]
x.append("a")
x.append("ab")
assert sorted(x, key=len) == ["b", "a", "ab"]
p = [(2, "a")]
p.append((1, "b"))
p.append((2, "0"))
assert sorted(p, key=lambda t: t[0]) == [(1, "b"), (2, "a"), (2, "0")]
assert sorted({"z": 1, "k": 2}) == ["k", "z"]
