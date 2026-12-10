class R:
    def get(self, k, d=None):
        return R()


v = [{"a": 1}, R()]
x = v[0].get("a")
assert x == 1
