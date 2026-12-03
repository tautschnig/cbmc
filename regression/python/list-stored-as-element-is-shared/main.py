STORE = []


def keep(l) -> None:
    STORE.append(l)


def via(a: list) -> None:
    keep(a)


class C:
    def __init__(self):
        self.rows = []

    def add(self, row: list) -> None:
        self.rows.append(row)


rows = []
row = [0]
rows.append(row)
row.append(1)
assert rows[0] == [0, 1]
rows[0].append(2)
assert row == [0, 1, 2]
q = [0, "x"]
via(q)
q.append(5)
assert len(STORE[0]) == 3
g = [0, "x"]
keep(g)
g = [1]
assert STORE[1] == [0, "x"]
c = C()
r = [1]
c.add(r)
r.append(2)
assert c.rows[0] == [1, 2]
grid = []
for i in range(3):
    line = [i]
    grid.append(line)
    line.append(9)
assert grid[1] == [1, 9]
