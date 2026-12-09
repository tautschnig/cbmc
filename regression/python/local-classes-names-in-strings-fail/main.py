def a():
    class Pt:
        def get(self):
            return "Pt"
    return Pt().get()


def b():
    class Pt:
        pass
    return 1


assert len(a()) != 2
