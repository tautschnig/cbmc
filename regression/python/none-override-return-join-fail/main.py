class Base:
    def m(self):
        pass


class Child(Base):
    def m(self):
        return 3


def call(o: Base):
    return o.m()


assert call(Base()) is None
assert call(Child()) == 3
assert call(Child()) is None
