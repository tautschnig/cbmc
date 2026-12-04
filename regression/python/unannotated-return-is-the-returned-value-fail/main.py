class E:
    pass


def same(x):
    return x


assert same(E()) == same(E())
