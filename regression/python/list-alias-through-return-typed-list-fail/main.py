def ident(l: list[int]) -> list[int]:
    return l
a = [0]
b = ident(a)
b.append(1)
assert len(a) == 1
