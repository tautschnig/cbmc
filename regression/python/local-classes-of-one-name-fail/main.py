def a():
    class Pt:
        def get(self):
            return "a"
    return Pt().get()


def b():
    class Pt:
        def get(self):
            return "b"
    return Pt().get()


assert a() == "b"
