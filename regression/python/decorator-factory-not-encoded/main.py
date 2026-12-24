def times(k):
    def deco(fn):
        def w(x):
            return fn(x) * k

        return w

    return deco


@times(3)
def c(x):
    return x + 1


assert c(1) == 6
