import collections


class Box:
    def __init__(self):
        self.v = 0

    def append(self, x):
        self.v = x

    def count(self, x):
        return 7


items = [Box(), [1]]
items[0].append(5)
items[1].append(2)
assert items[1] == [1, 2]
assert items[0].v == 5
rows = [[1], [3]]
rows[1].insert(0, 2)
assert rows[1] == [2, 3, 5]
for r in rows:
    r.extend([5])
assert rows[0] == [1, 5]
assert rows[1].count(5) == 1
assert items[0].count(5) == 7
x = rows[1].pop()
assert x == 5
assert rows[1] == [2, 3]
