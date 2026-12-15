a = ["b", "a", "ab"]
b = []
b.append("q")
b.append("p")
assert sorted(a) == ["a", "ab", "b"]
assert sorted(b) == ["q", "p"]
assert b[0] > b[1]
b.sort()
assert b == ["p", "q"]
assert min(a) == "a" and max(b) == "q"
assert sorted(a, key=len)[2] == "ab"
assert sorted({"z": 1, "k": 2}) == ["k", "z"]
