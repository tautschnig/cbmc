class C:
    def __init__(self, d: dict):
        self.d = d

    def get(self) -> dict:
        return self.d


a = {"x": 1}
c = C(a)
c.d["y"] = 2
assert len(a) == 2
g = c.get()
g["z"] = 3
assert a["z"] == 3
assert c.d is a
cs = []
for i in range(3):
    cs.append(C({"n": i}))
cs[1].d["m"] = 9
assert len(cs[0].d) == 1
assert cs[1].d["m"] == 9
w = {"x": 1}
e = C(w)
e.d["y"] = "s"
assert w["y"] == "s"
