rows = []
for i in range(2):
    s = {i}
    s.add(5)
    rows.append(s)
assert not (len(rows[0]) == 2 and 5 in rows[1])
d = {1: 2}
d[3] = 4
L = [d]
assert len(L[0]) == 2
