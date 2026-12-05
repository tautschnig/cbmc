def h(x):
    return x


h(5)
s = h("abca")
assert s.count("a") == 2
assert s.index("c") == 2
l = h([3, 4, 3])
assert l.count(3) == 2
assert l.index(4) == 1
