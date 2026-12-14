def f(fmt, a):
    return fmt % (a,)


s = f("%s!", "a")
try:
    f(3, "a")
    r = 0
except TypeError:
    r = 1
assert r == 1
