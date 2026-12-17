class Node:
    def __init__(self, n):
        self.n = n
        self.child = None
        if n > 0:
            c = Node(n - 1)
            self.child = c


class A:
    def f(self, n):
        x = n
        if n > 0:
            self.f(n - 1)
        return x

    def g(self, c):
        if c:
            y = 1
        return y


def unbound(a):
    try:
        a.g(False)
        return False
    except UnboundLocalError:
        return True


r = Node(2)
assert r.child.n == 1 and r.child.child.n == 0
a = A()
assert a.f(2) == 0
assert a.g(True) == 1 and unbound(a)
