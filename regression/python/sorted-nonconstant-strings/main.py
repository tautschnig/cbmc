a = ["b"]
a.append("a")
s = sorted(a)
assert s[0] == "a"
assert s[1] == "b"
