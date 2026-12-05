a = [1, 2]
a.pop()
assert [1] in [a, [7]]
assert [2] not in [a, [7]]
xs = [1, "a"]
xs.pop()
assert [1] in [xs, [7]]
assert (1, [2]) in [(1, [2]), (3, [4])]
rows = [[0, 1], [2]]
assert [2] in rows
