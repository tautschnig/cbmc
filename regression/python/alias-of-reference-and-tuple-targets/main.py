class C:
    def __init__(self):
        self.v = 0


def grow(l: list) -> int:
    m = l
    for i in range(2):
        m.append(i)
    return len(l)


def put(d: dict) -> None:
    e = d
    e["k"] = 1


def pair(l: list) -> None:
    m, n = l, 2
    m.append(n)


assert grow([0]) == 3
x = {"a": 0}
put(x)
assert x == {"a": 0, "k": 1}
a = [0]
pair(a)
assert a == [0, 2]
b, c = a, 1
b.append(3)
assert a == [0, 2, 3]
assert c == 1
p = C()
q, r = p, 3
q.v = 7
assert p.v == 7
