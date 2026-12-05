class T:
    def __init__(self):
        self.rows = [[0], [1]]

    def get(self, i: int) -> list:
        return self.rows[i]


def first(rows: list) -> list:
    return rows[0]


grid = [[0], [1]]
for r in grid:
    r.append(7)
assert grid == [[0, 7], [1, 7]]
t = T()
t.get(0).append(5)
assert t.rows[0] == [0, 5]
first(grid).append(8)
assert grid[0] == [0, 7, 8]
recs = [{"a": 0}, {"a": 5}]
for rec in recs:
    rec["a"] = 1
assert recs[1]["a"] == 1
items = [{"Key": "Name", "Value": "test"}]
m = {x["Key"]: x["Value"] for x in items}
assert m["Name"] == "test"
assert "Env" not in m
