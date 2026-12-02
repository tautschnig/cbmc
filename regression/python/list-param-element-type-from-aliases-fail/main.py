# PLR 3.1: an argument is the object itself.
def ident(l: list) -> list:
    return l


def ident_any(l):
    return l


def add_both(x: list, y: list) -> None:
    x.append(1)
    y.append(2)


def length_after(x: list, y: list) -> int:
    x.append(3)
    return len(y)


a = [0]
b = ident(a)
b.append(5)
assert len(a) == 1
a.append(6)
assert len(b) == 3

c = [0]
d = ident_any(c)
d.append(7)
assert c == [0, 7]

e = [0]
add_both(e, e)
assert e == [0, 1, 2]
assert length_after(e, e) == 4
