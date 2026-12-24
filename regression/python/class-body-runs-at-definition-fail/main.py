registry = []
d = {"k": 1}


class O:
    a = 1


o = O()


class K:
    registry.append("K")
    d["k"] = 2
    o.a = 7
    size = 3


def inner():
    class L:
        registry.append("L")

    return L


assert not (registry == ["K"])
assert d["k"] == 2
assert o.a == 7
assert K.size == 3
inner()
assert registry == ["K", "L"]
