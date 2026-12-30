s = {x for x in [1, 1]}
assert s == {1}
c = {x % 3 for x in range(6)}
t = (c, 1)
assert isinstance(t[0], set)
rows = []
i = 1
u = {i}
u.add(5)
rows.append(u)
assert len(rows[0]) == 2
assert 5 in rows[0]
