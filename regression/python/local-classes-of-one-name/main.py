class Pt:
    def get(self):
        return "m"


def a():
    class Pt:
        def __init__(self):
            self.x = 1

        def get(self):
            return "a"

    def inner():
        return Pt().get()
    return inner() + str(Pt().x)


def b():
    class Pt:
        def __init__(self):
            self.x = 2

        def get(self):
            return "b"
    return Pt().get() + str(Pt().x)


assert a() == "a1"
assert b() == "b2"
assert Pt().get() == "m"
