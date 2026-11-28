import math
a = ["b"]
a.append("a")
s = sorted(a)
assert s[0] == "a" and s[1] == "b"
w = ["bb", "ba"]
w.append("a")
w.sort()
assert w == ["a", "ba", "bb"]
assert sorted(w, reverse=True) == ["bb", "ba", "a"]
assert min(w) == "a" and max(w) == "bb"
t = [(2, "x"), (1, "y")]
t.append((1, "a"))
assert sorted(t) == [(1, "a"), (1, "y"), (2, "x")]
assert min(t) == (1, "a") and max(t) == (2, "x")
