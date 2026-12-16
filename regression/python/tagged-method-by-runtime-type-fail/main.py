class A:
    def __init__(self):
        self.v = 1

    def m(self):
        return self.v


class B(A):
    def __init__(self):
        self.v = 2


class D:
    def m(self):
        return 40


def attr_error(f):
    try:
        f()
        return False
    except AttributeError:
        return True


vs = [D(), B(), None, [1, 2], {"a": 1}, "ab", (1, 2), {3}]
assert vs[1].m() == 2 and vs[0].m() == 40
assert not attr_error(lambda: vs[2].m())
assert vs[3].pop() == 2 and vs[3] == [1]
assert vs[4].get("a") == 1 and attr_error(lambda: vs[3].get("a"))
assert vs[5].count("a") == 1 and vs[6].count(1) == 1
assert attr_error(lambda: vs[6].pop()) and attr_error(lambda: vs[5].get("a"))
assert vs[7].add(4) is None and 4 in vs[7]
assert vs[3].append(5) is None and vs[3] == [1, 5]
