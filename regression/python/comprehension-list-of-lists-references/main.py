import collections


def f():
    rows = [[] for _ in range(2)]
    for r in rows:
        r.append(1)
    return rows[0] + rows[1]


queue = [[] for i in range(3)]
for q in queue:
    q.append("a")
queue[1].append("b")
assert queue[1] == ["a", "b"]
assert queue[0] == ["a"]
x = queue[1].pop(0)
assert x == "a"
assert queue[1] == ["b"]
assert f() == [1, 1]
ds = [{} for i in range(2)]
for d in ds:
    d["k"] = 1
assert ds[1]["k"] == 1
grid = [[i] for i in range(4) if i % 2]
for g in grid:
    g.append(0)
assert grid == [[1, 0], [3, 0]]
