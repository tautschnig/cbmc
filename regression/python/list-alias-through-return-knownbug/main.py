def ident(l: list) -> list:
    return l
a = [0]
b = ident(a)
b.append(1)
assert len(a) == 1
