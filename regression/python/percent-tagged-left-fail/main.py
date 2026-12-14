def f(fmt, a):
    return fmt % (a,)


s = f("%s!", "a")
t = f(3, "a")
