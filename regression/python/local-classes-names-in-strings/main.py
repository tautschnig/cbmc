def a():
    class Pt:
        def get(self):
            return "Pt"
    return Pt().get()


def b():
    class Pt:
        def get(self):
            return "b"
    return Pt().get()


assert len(a()) == 2
assert b() == "b"
