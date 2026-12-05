G = []


def store() -> None:
    global G
    l = [0]
    G = l
    l.append(1)


def outer() -> list:
    data = [0]

    def inner() -> list:
        return data

    inner().append(1)
    return data


class O:
    def __init__(self):
        self.items = []


store()
assert G == [0, 1]
assert outer() == [0, 1]
o = O()
xs = [0]
o.items = xs
xs.append(1)
assert o.items == [0, 1]
