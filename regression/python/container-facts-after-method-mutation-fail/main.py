class C:
    def put(self, d: dict[str, int], k: str, v: int):
        d[k] = v

    def drop(self, d: dict[str, int], k: str):
        d.pop(k)


c = C()
m = {"a": 1}
c.put(m, "b", 2)
assert "b" not in m
assert m["b"] == 2
c.drop(m, "a")
assert "a" not in m
assert len(m) == 1
