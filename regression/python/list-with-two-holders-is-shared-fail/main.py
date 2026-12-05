G = []


def store() -> None:
    global G
    l = [0]
    G = l
    l.append(1)


store()
assert G != [0, 1]
