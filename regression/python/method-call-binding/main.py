import logging


class C:
    def m(self, msg, *args, **kwargs):
        return len(args) * 10 + len(kwargs)

    def a(self, *args):
        return args[0] if args else -1

    def p(self, x, y=3):
        return x + y

    q = p


c = C()
assert c.m("a", 1, 2) == 20 and c.m("a", x=1) == 1
assert c.a(5) == 5 and c.a() == -1
vs = [c, 1]
assert vs[0].m("a", 1, 2) == 20
f = c.m
assert f("a", 1, 2) == 20
g = c.p
assert g(1) == 4 and g(1, y=5) == 6
assert c.q(2) == 5 and C.q(c, 1, 1) == 2
LOG = logging.getLogger(__name__)
LOG.warning("x %s", 1)
LOG.warn("y")
