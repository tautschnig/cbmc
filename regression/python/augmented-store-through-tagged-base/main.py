class C:
    def __init__(self):
        self.m = [{"a": 1}, 2]


ds = [{"a": i} for i in range(2)]
for d in ds:
    d["a"] += 10
assert ds[1]["a"] == 11
assert ds[0]["a"] == 10
v = [{"a": "x"}, 1]
v[0]["a"] += "y"
assert v[0]["a"] == "xy"
w = [[1, 2], "s"]
x = w[0]
x[1] += 5
assert w[0] == [1, 7]
c = C()
c.m[0]["a"] += 4
assert c.m[0]["a"] == 5
