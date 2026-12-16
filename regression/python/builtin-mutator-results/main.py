xs = [3, 1, 2]
assert xs.append(5) is None and xs == [3, 1, 2, 5]
r = xs.insert(0, 9)
assert r is None and xs[0] == 9 and len(xs) == 5
assert xs.sort() is None and xs == [1, 2, 3, 5, 9]
assert xs.remove(5) is None and xs.reverse() is None and xs == [9, 3, 2, 1]
d = {"a": 1}
assert d.update(c=4) is None and d == {"a": 1, "c": 4}
s = {1, 2, 3}
assert s.intersection_update({1, 5}) is None and s == {1}
s.update({8})
assert s == {1, 8}
assert s.add(2) is None and 2 in s
assert d.clear() is None and len(d) == 0
