class A:
    x = 1

    def get(self):
        return self.x

    @classmethod
    def c(cls):
        return cls.x


class B(A):
    x = 5


class C(B):
    pass


assert not (B().get() == 5)
assert B.c() == 5 and C.c() == 5 and A.c() == 1
B.x = 7
assert C().get() == 7 and A().get() == 1
