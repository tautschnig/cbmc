class A:
    def g(self):
        return 1

    def via_self(self):
        return self.g()

    def __len__(self):
        return 1

    def __getitem__(self, i):
        return 1


class B(A):
    def g(self):
        return 2

    def __len__(self):
        return 2


class C(B):
    pass


class D(C):
    def g(self):
        return super().g() + 2

    def __getitem__(self, i):
        return 4


def h(a: A):
    return a.g(), len(a), a[0]


assert h(A()) == (1, 1, 1)
assert h(C()) == (2, 2, 1)
assert h(D()) == (1, 1, 1)
assert D().via_self() == 4 and C().via_self() == 2
assert A.g(D()) == 1 and B.g(D()) == 2
