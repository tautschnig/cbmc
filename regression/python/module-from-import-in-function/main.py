def scale(x):
    return 100


def use():
    from m2 import scale
    return scale(1)


assert use() == 3
assert scale(1) == 100
