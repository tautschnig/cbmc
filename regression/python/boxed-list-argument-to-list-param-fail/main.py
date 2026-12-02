class C:
    def __init__(self):
        self.items = []


class F:
    def fill(self, xs: list[int]) -> None:
        xs.append(7)

    def fill_any(self, xs: list) -> None:
        xs.append("s")


def fill(xs: list[int]) -> None:
    xs.append(8)


c = C()
F().fill(c.items)
assert len(c.items) == 0
F().fill_any(c.items)
assert c.items == [7, "s"]
d = C()
fill(d.items)
assert d.items == [8]
