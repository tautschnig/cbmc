G = [0]


def add_global() -> None:
    G.append("s")


def outer(l: list) -> None:
    def inner() -> None:
        l.append("t")

    inner()


def by_keyword(l: list) -> None:
    l.append(2.5)


add_global()
assert G[1] == "s"
a = [0]
outer(a)
assert a[1] == "t"
b = [0]
by_keyword(l=b)
assert b[1] == 2.5
